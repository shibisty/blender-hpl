// hplBridge (HPL2): host process of blender-hpl. Started by the add-on in the game folder (cwd), it creates the
// engine as the game does (cLuxBase::InitEngine), loads the game's resources.cfg, adds the add-on's scene folder
// and serves the HPB protocol (doc/protocol.md).
//
//   hplBridge -hpb_port 47011 -hpb_data <scene dir> [-hpb_w 1920 -hpb_h 1080] [-hpb_show] [-hpb_log file]
//             [-hpb_resources resources.cfg] [-hpb_ssao 0|1] [-hpb_edge_smooth 0|1] [-hpb_shadow_quality 0..2]
//             [-hpb_shadow_res 0..2] [-hpb_sun_shadow_size 4096] [-hpb_parallax 0|1] [-hpb_parallax_quality 0..2]
//
// The frame loop is cEngine::Run without its busy wait: the world is rendered only while a frame is requested.
#include "hpb_bridge.h"

#include <SDL.h>
#include <stdlib.h>
#include <string.h>

using namespace hpl;

CHpbArgs::CHpbArgs()
	: port(47011), screen_w(1920), screen_h(1080), show_window(false),
	  resources_cfg("resources.cfg"), log_file("hpb_hpl2.log"),
	  shadow_quality(eShadowMapQuality_High), shadow_res(eShadowMapResolution_High), sun_shadow_size(4096),
	  parallax_quality(eParallaxQuality_High), ssao_samples(8),
	  ssao(true), edge_smooth(true), parallax(true), refraction(true), world_reflection(true)
{
}

// -key value pairs; values may be quoted ("C:\a b\c")
void CHpbArgs::parse(const std::string& cmdline)
{
	std::vector<std::string> t;
	std::string cur; bool q = false, have = false;
	for (size_t i = 0; i < cmdline.size(); ++i)
	{
		char c = cmdline[i];
		if (c == '"') { q = !q; have = true; continue; }
		if (!q && (c == ' ' || c == '\t')) { if (have) { t.push_back(cur); cur.clear(); have = false; } continue; }
		cur += c; have = true;
	}
	if (have) t.push_back(cur);
	for (size_t i = 0; i < t.size(); ++i)
	{
		const std::string& k = t[i];
		const char* v = i + 1 < t.size() ? t[i + 1].c_str() : "";
		if		(k == "-hpb_port")				{ port = (unsigned short)atoi(v); ++i; }
		else if (k == "-hpb_w")					{ screen_w = atoi(v); ++i; }
		else if (k == "-hpb_h")					{ screen_h = atoi(v); ++i; }
		else if (k == "-hpb_show")				{ show_window = true; }
		else if (k == "-hpb_data")				{ data_dir = v; ++i; }
		else if (k == "-hpb_resources")			{ resources_cfg = v; ++i; }
		else if (k == "-hpb_log")				{ log_file = v; ++i; }
		else if (k == "-hpb_ssao")				{ ssao = atoi(v) != 0; ++i; }
		else if (k == "-hpb_ssao_samples")		{ ssao_samples = atoi(v); ++i; }
		else if (k == "-hpb_edge_smooth")		{ edge_smooth = atoi(v) != 0; ++i; }
		else if (k == "-hpb_shadow_quality")	{ shadow_quality = atoi(v); ++i; }
		else if (k == "-hpb_shadow_res")		{ shadow_res = atoi(v); ++i; }
		else if (k == "-hpb_sun_shadow_size")	{ sun_shadow_size = atoi(v); ++i; }
		else if (k == "-hpb_parallax")			{ parallax = atoi(v) != 0; ++i; }
		else if (k == "-hpb_parallax_quality")	{ parallax_quality = atoi(v); ++i; }
		else if (k == "-hpb_refraction")		{ refraction = atoi(v) != 0; ++i; }
		else if (k == "-hpb_reflection")		{ world_reflection = atoi(v) != 0; ++i; }
	}
}

// a fallback material for submeshes whose .mat is missing (written next to the scene files)
static void write_default_material(const std::string& dir)
{
	if (dir.empty()) return;
	std::string path = dir + "/hpb_default.mat";
	FILE* f = fopen(path.c_str(), "wb");
	if (!f) return;
	fputs("<Material>\n"
		  "    <Main DepthTest=\"true\" PhysicsMaterial=\"Default\" Type=\"SolidDiffuse\" />\n"
		  "    <TextureUnits>\n"
		  "        <Diffuse File=\"hpb_default.tga\" Mipmaps=\"true\" Type=\"2D\" Wrap=\"Repeat\" />\n"
		  "    </TextureUnits>\n"
		  "    <SpecificVariables />\n"
		  "</Material>\n", f);
	fclose(f);
	// 2x2 light grey TGA (uncompressed, 32 bit)
	std::string tga = dir + "/hpb_default.tga";
	f = fopen(tga.c_str(), "wb");
	if (!f) return;
	unsigned char hdr[18] = { 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 2, 0, 32, 8 };
	fwrite(hdr, 1, 18, f);
	for (int i = 0; i < 4; ++i) { unsigned char px[4] = { 180, 180, 180, 255 }; fwrite(px, 1, 4, f); }
	fclose(f);
	// 64x1 white: the falloff (distance and spot cone) of the sun - even light over its whole frustum
	f = fopen((dir + "/hpb_flat_falloff.tga").c_str(), "wb");
	if (!f) return;
	unsigned char hdr1[18] = { 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 64, 0, 1, 0, 32, 8 };
	fwrite(hdr1, 1, 18, f);
	for (int i = 0; i < 64; ++i) { unsigned char px[4] = { 255, 255, 255, 255 }; fwrite(px, 1, 4, f); }
	fclose(f);
	// white faces of the background sky box (hpb_sky), tinted with the background colour
	static const char* sides[6] = { "pos_x", "neg_x", "pos_y", "neg_y", "pos_z", "neg_z" };
	for (int s = 0; s < 6; ++s)
	{
		f = fopen((dir + "/hpb_sky_" + sides[s] + ".tga").c_str(), "wb");
		if (!f) continue;
		unsigned char hdr4[18] = { 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 0, 4, 0, 32, 8 };
		fwrite(hdr4, 1, 18, f);
		for (int i = 0; i < 16; ++i) { unsigned char px[4] = { 255, 255, 255, 255 }; fwrite(px, 1, 4, f); }
		fclose(f);
	}
}

int hplMain(const tString& asCommandLine)
{
	CHpbArgs args;
	args.parse(asCommandLine);
	SetLogFile(cString::To16Char(args.log_file));
	Log("blender-hpl host %s, command line: %s\n", HPB_EXHIBIT, asCommandLine.c_str());

	// renderer settings: as cLuxBase::InitEngine with the game's options at their highest
	iRenderer::SetShadowMapQuality((eShadowMapQuality)args.shadow_quality);
	iRenderer::SetShadowMapResolution((eShadowMapResolution)args.shadow_res);
	iRenderer::SetParallaxQuality((eParallaxQuality)args.parallax_quality);
	iRenderer::SetParallaxEnabled(args.parallax);
	iRenderer::SetRefractionEnabled(args.refraction);
	cRendererDeferred::SetSSAOBufferSizeDiv(1);
	cRendererDeferred::SetSSAONumOfSamples(args.ssao_samples);
	cRendererDeferred::SetSSAOLoaded(args.ssao);
	cRendererDeferred::SetGBufferType(eDeferredGBuffer_32Bit);
	cRendererDeferred::SetNumOfGBufferTextures(3);
	cRendererDeferred::SetEdgeSmoothLoaded(args.edge_smooth);
	cRendererDeferred::SetOcclusionTestLargeLights(true);
	cResources::SetCreateAndLoadCompressedMaps(false);

	cEngineInitVars vars;
	vars.mGraphics.mvScreenSize = cVector2l(args.screen_w, args.screen_h);
	vars.mGraphics.mbFullscreen = false;
	vars.mGraphics.msWindowCaption = std::string("blender-hpl ") + HPB_EXHIBIT;
	vars.mSound.mlMaxChannels = 8;

	cEngine* engine = CreateHPLEngine(eHplAPI_OpenGL, eHplSetup_All, &vars);
	engine->GetGraphics()->GetLowLevel()->SetVsyncActive(false, false);
	if (!args.show_window)
	{
		SDL_Window* win = SDL_GL_GetCurrentWindow();
		if (win) SDL_HideWindow(win);
	}

	cMaterialManager* mats = engine->GetResources()->GetMaterialManager();
	mats->SetTextureFilter(eTextureFilter_Trilinear);
	mats->SetTextureAnisotropy(8.0f);

	if (!engine->GetResources()->LoadResourceDirsFile(args.resources_cfg))
		Warning("[hpb] can't load %s (cwd must be the game folder)\n", args.resources_cfg.c_str());
	if (!args.data_dir.empty())
	{
		write_default_material(args.data_dir);
		engine->GetResources()->AddResourceDir(cString::To16Char(args.data_dir), true);
	}

	CHpbBridge* bridge = hplNew(CHpbBridge, (engine, args));

	cUpdater* up = engine->GetUpdater();
	iLowLevelGraphics* low = engine->GetGraphics()->GetLowLevel();
	cScene* scene = engine->GetScene();
	const float step = 1.0f / 60.0f;

	up->BroadcastMessageToAll(eUpdateableMessage_OnStart);
	Log("[hpb] running\n");
	// world time runs at the game's 60 updates per second of real time (flickering lamps, particles, fog),
	// whether frames are requested or not
	unsigned long t_prev = cPlatform::GetApplicationTime();
	float pending_time = 0;
	while (!bridge->quit() && !engine->GetGameIsDone())
	{
		unsigned long t_now = cPlatform::GetApplicationTime();
		pending_time += (float)(t_now - t_prev) / 1000.0f;
		t_prev = t_now;
		for (int n = 0; pending_time >= step && n < 4; ++n)
		{
			up->RunMessage(eUpdateableMessage_PreUpdate, step);
			up->RunMessage(eUpdateableMessage_Update, step);
			up->RunMessage(eUpdateableMessage_PostUpdate, step);
			pending_time -= step;
		}
		if (pending_time > step) pending_time = 0;		// slow frames: drop the backlog, do not run ahead
		bridge->poll();
		if (!bridge->wants_render())
		{
			cPlatform::Sleep(2);
			continue;
		}
		up->RunMessage(eUpdateableMessage_OnDraw, step);
		scene->Render(step, tSceneRenderFlag_All);
		up->RunMessage(eUpdateableMessage_OnPostRender, step);
		bridge->after_render();
		low->FlushRendering();
		low->SwapBuffers();
		up->RunMessage(eUpdateableMessage_OnPostBufferSwap);
	}
	up->BroadcastMessageToAll(eUpdateableMessage_OnExit);
	Log("[hpb] exit\n");

	hplDelete(bridge);
	DestroyHPLEngine(engine);
	return 0;
}
