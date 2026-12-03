// hplBridge for HPL2: commands, the Blender world, frames. See hpb_bridge.h and doc/protocol.md.
#include "hpb_bridge.h"

#include <GL/glew.h>
#include "graphics/RendererDeferred.h"
#include "impl/SDLTexture.h"

// The deferred renderer keeps one "High" shadow map of 1024x1024 (cRendererDeferred constructor) - for the sun
// over a whole street that is still blocky. The host swaps it for a bigger one through the renderer's protected
// members (the engine stays as it is). The old map is left allocated: the renderer frees only its list.
namespace {
	struct HpbShadowMaps : public hpl::iRenderer
	{
		static void set_high(hpl::iRenderer* r, int size)
		{
			if (!r) return;
			HpbShadowMaps* a = static_cast<HpbShadowMaps*>(r);
			a->mvShadowMapData[hpl::eShadowMapResolution_High].clear();
			a->CreateAndAddShadowMap(hpl::eShadowMapResolution_High, hpl::cVector3l(size, size, 1), hpl::ePixelFormat_Depth24);
			hpl::Log("[hpb] sun shadow map %dx%d\n", size, size);
		}
	};
}
#include <math.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

using namespace hpl;

static const char* exhibit_name() { return HPB_EXHIBIT; }

cMatrixf hpb_matrix(const float* m)
{
	return cMatrixf(m[0], m[1], m[2], m[3],
					m[4], m[5], m[6], m[7],
					m[8], m[9], m[10], m[11],
					m[12], m[13], m[14], m[15]);
}

static float srgb_to_linear(float c)
{
	if (c <= 0.04045f) return c / 12.92f;
	return powf((c + 0.055f) / 1.055f, 2.4f);
}

// ---------------------------------------------------------------------------------------------------

CHpbBridge::CHpbBridge(cEngine* engine, const CHpbArgs& args)
	: m_engine(engine), m_args(args), m_quit(false),
	  m_world(0), m_world_is_map(false), m_camera(0), m_viewport(0), m_post(0), m_bloom(0),
	  m_fb(0), m_fb_tex(0), m_fb_depth(0), m_fb_w(0), m_fb_h(0),
	  m_sun(0), m_sun_on(false), m_ambient(0), m_name_seq(0), m_frame_no(0)
{
	m_frame.active = false;
	m_sun_dir[0] = 0; m_sun_dir[1] = -1; m_sun_dir[2] = 0;
	m_sun_color[0] = m_sun_color[1] = m_sun_color[2] = 1;
	m_bg[0] = m_bg[1] = m_bg[2] = 0;
	m_cam_far = 500.0f;
	m_sun_shadow = true;
	m_cam_set = false;
	m_vis_valid = false;
	for (int i = 0; i < 3; ++i) { m_cam_f[i] = m_cam_r[i] = m_cam_u[i] = 0; m_vis_mn[i] = m_vis_mx[i] = 0; }
	m_sun_c[0] = m_sun_c[1] = m_sun_c[2] = 0; m_sun_r = 0;

	char prefix[64]; sprintf(prefix, "hpb_%u", (unsigned)args.port);
	m_shm.set_prefix(prefix);

	create_view();
	set_world(m_engine->GetScene()->CreateWorld("hpb_scene"), false, "");

	if (m_srv.start(args.port))	Log("[hpb] listening on 127.0.0.1:%u\n", (unsigned)args.port);
	else						Error("[hpb] can't listen on 127.0.0.1:%u\n", (unsigned)args.port);
}

CHpbBridge::~CHpbBridge()
{
	m_srv.stop();
	clear_scene();
	destroy_target();
}

std::string CHpbBridge::unique_name(const char* prefix)
{
	char n[64]; sprintf(n, "%s_%u", prefix, ++m_name_seq);
	return n;
}

// --- view: camera, viewport with the game's renderer and post effects --------------------------------

void CHpbBridge::create_view()
{
	cScene* scene = m_engine->GetScene();
	cGraphics* gfx = m_engine->GetGraphics();

	m_camera = scene->CreateCamera(eCameraMoveMode_Fly);
	m_camera->SetRotateMode(eCameraRotateMode_Matrix);
	m_camera->SetFOV(cMath::ToRad(60.0f));
	m_camera->SetNearClipPlane(0.05f);
	m_camera->SetFarClipPlane(500.0f);
	m_camera->SetPosition(cVector3f(0, 2, 5));

	m_viewport = scene->CreateViewport(m_camera, 0);
	m_viewport->SetRenderer(gfx->GetRenderer(eRenderer_Main));
	if (m_args.shadow_res == eShadowMapResolution_High && m_args.sun_shadow_size > 1024)
		HpbShadowMaps::set_high(gfx->GetRenderer(eRenderer_Main), m_args.sun_shadow_size);
	m_viewport->SetVisible(false);					// rendered only while a frame is pending
	m_viewport->GetRenderSettings()->mClearColor = cColor(0, 0, 0, 1);

	// post effects as in the game (cLuxMapHandler): bloom on, the rest are gameplay effects
	m_post = gfx->CreatePostEffectComposite();
	m_viewport->SetPostEffectComposite(m_post);
	cPostEffectParams_Bloom bloomParams;
	bloomParams.mfBlurSize = 1.0f;
	m_bloom = gfx->CreatePostEffect(&bloomParams);
	if (m_bloom) m_post->AddPostEffect(m_bloom, 100);

	cRenderSettings* rs = m_viewport->GetRenderSettings();
	rs->mbSSAOActive = m_args.ssao;
	rs->mbUseEdgeSmooth = m_args.edge_smooth;
	rs->mbRenderWorldReflection = m_args.world_reflection;
}

void CHpbBridge::set_world(cWorld* world, bool is_map, const std::string& level)
{
	clear_scene();
	cWorld* old = m_world;
	m_world = world;
	m_world_is_map = is_map;
	m_level = level;
	m_viewport->SetWorld(m_world);
	if (old) m_engine->GetScene()->DestroyWorld(old);
	update_sun();
	update_background();
}

void CHpbBridge::clear_scene()
{
	while (!m_objects.empty()) remove_object(m_objects.begin()->first);
	while (!m_lights.empty()) remove_light(m_lights.begin()->first);
	if (m_world)
	{
		if (m_sun) m_world->DestroyLight(m_sun);
		if (m_ambient) m_world->DestroyLight(m_ambient);
	}
	m_sun = 0;
	m_ambient = 0;
}

void CHpbBridge::remove_object(unsigned int oid)
{
	std::map<unsigned int, Object>::iterator it = m_objects.find(oid);
	if (it == m_objects.end()) return;
	if (m_world && it->second.entity)
		m_world->DestroyMeshEntity(it->second.entity);		// the entity releases its mesh (cMeshManager::Destroy)
	m_objects.erase(it);
}

void CHpbBridge::remove_light(unsigned int lid)
{
	std::map<unsigned int, Light>::iterator it = m_lights.find(lid);
	if (it == m_lights.end()) return;
	if (m_world && it->second.light) m_world->DestroyLight(it->second.light);
	m_lights.erase(it);
}

bool CHpbBridge::scene_bounds(cVector3f& mn, cVector3f& mx)
{
	bool any = false;
	for (std::map<unsigned int, Object>::iterator it = m_objects.begin(); it != m_objects.end(); ++it)
	{
		cBoundingVolume* bv = it->second.entity->GetBoundingVolume();
		if (!bv) continue;
		cVector3f a = bv->GetMin(), b = bv->GetMax();
		if (!any) { mn = a; mx = b; any = true; continue; }
		mn.x = cMath::Min(mn.x, a.x); mn.y = cMath::Min(mn.y, a.y); mn.z = cMath::Min(mn.z, a.z);
		mx.x = cMath::Max(mx.x, b.x); mx.y = cMath::Max(mx.y, b.y); mx.z = cMath::Max(mx.z, b.z);
	}
	return any;
}

// HPL2 has no directional light: the Blender Sun becomes a far shadow-casting spot light covering the scene.
void CHpbBridge::update_sun()
{
	if (!m_world) return;
	if (!m_sun_on)
	{
		if (m_sun) { m_world->DestroyLight(m_sun); m_sun = 0; }
		return;
	}
	cVector3f mn(-10, -10, -10), mx(10, 10, 10);
	scene_bounds(mn, mx);
	const cVector3f scene_c = (mn + mx) * 0.5f;
	const float scene_r = cMath::Max(cMath::Vector3Dist(mn, mx) * 0.5f, 5.0f);
	// One shadow map over the whole scene gives metre-sized texels on a big scene. The sun covers only what the
	// camera can see: the box around the camera's frustum (up to the farthest corner of the scene or the far
	// plane) clipped by the scene's box. Off-screen parts of the scene stay unlit, which the frame never shows.
	if (m_cam_set && m_camera)
	{
		cVector3f cam = m_camera->GetPosition();
		cVector3f f(m_cam_f[0], m_cam_f[1], m_cam_f[2]), rt(m_cam_r[0], m_cam_r[1], m_cam_r[2]),
				  up(m_cam_u[0], m_cam_u[1], m_cam_u[2]);
		float reach = 0;
		for (int i = 0; i < 8; ++i)
		{
			cVector3f c((i & 1) ? mx.x : mn.x, (i & 2) ? mx.y : mn.y, (i & 4) ? mx.z : mn.z);
			reach = cMath::Max(reach, cMath::Vector3Dist(cam, c));
		}
		float d = cMath::Min(reach, m_cam_far);
		float ty = tanf(m_camera->GetFOV() * 0.5f) * 1.05f;
		float asp = m_camera->GetAspect() > 0 ? m_camera->GetAspect() : 16.0f / 9.0f;
		float tx = ty * asp;
		cVector3f vmn = cam, vmx = cam;
		for (int i = 0; i < 4; ++i)
		{
			cVector3f p = cam + f * d + rt * (((i & 1) ? tx : -tx) * d) + up * (((i & 2) ? ty : -ty) * d);
			vmn.x = cMath::Min(vmn.x, p.x); vmn.y = cMath::Min(vmn.y, p.y); vmn.z = cMath::Min(vmn.z, p.z);
			vmx.x = cMath::Max(vmx.x, p.x); vmx.y = cMath::Max(vmx.y, p.y); vmx.z = cMath::Max(vmx.z, p.z);
		}
		cVector3f cmn(cMath::Max(mn.x, vmn.x), cMath::Max(mn.y, vmn.y), cMath::Max(mn.z, vmn.z));
		cVector3f cmx(cMath::Min(mx.x, vmx.x), cMath::Min(mx.y, vmx.y), cMath::Min(mx.z, vmx.z));
		if (m_vis_valid)
		{
			// what the previous frame really showed: much tighter than the frustum (walls and ground stop the view)
			const float pad = 2.0f;
			vmn = cVector3f(m_vis_mn[0] - pad, m_vis_mn[1] - pad, m_vis_mn[2] - pad);
			vmx = cVector3f(m_vis_mx[0] + pad, m_vis_mx[1] + pad, m_vis_mx[2] + pad);
			cVector3f vmn2(cMath::Max(mn.x, vmn.x), cMath::Max(mn.y, vmn.y), cMath::Max(mn.z, vmn.z));
			cVector3f vmx2(cMath::Min(mx.x, vmx.x), cMath::Min(mx.y, vmx.y), cMath::Min(mx.z, vmx.z));
			if (vmn2.x < vmx2.x && vmn2.y < vmx2.y && vmn2.z < vmx2.z) { cmn = vmn2; cmx = vmx2; }
		}
		if (cmn.x < cmx.x && cmn.y < cmx.y && cmn.z < cmx.z) { mn = cmn; mx = cmx; }
	}
	cVector3f center = (mn + mx) * 0.5f;
	float r = cMath::Max(cMath::Vector3Dist(mn, mx) * 0.5f, 5.0f);
	cVector3f dir = cMath::Vector3Normalize(cVector3f(m_sun_dir[0], m_sun_dir[1], m_sun_dir[2]));
	// the light stands outside the whole scene, so casters between the sun and the visible part (a house off
	// screen) are inside its frustum; the near plane is in front of the whole scene, the far one just behind the view
	float reach = cMath::Vector3Dist(center, scene_c) + scene_r;
	float dist = cMath::Max(r * 4.0f, reach * 1.1f + 1.0f);
	cVector3f pos = center - dir * dist;

	if (!m_sun)
	{
		m_sun = m_world->CreateLightSpot("hpb_sun", "", false);
		m_sun->SetCastShadows(true);
		m_sun->SetShadowMapResolution(eShadowMapResolution_High);
		if (!m_args.data_dir.empty())
		{
			// no cone or distance falloff: a parallel-like light over the whole scene (the falloff maps of
			// spot lights would leave a lit circle fading with distance)
			cTextureManager* tm = m_engine->GetResources()->GetTextureManager();
#ifdef HPB_AMFP
			// AMFP has no falloff map: attenuation = pow(1 - d/radius, Falloff * 0.8); a Falloff of ~0 makes it flat
			m_sun->SetFalloff(0.001f);
			Log("[hpb] sun: falloff curve flat\n");
#else
			iTexture* flat = tm->Create1D("hpb_flat_falloff.tga", false);
			if (flat) m_sun->SetFalloffMap(flat);
			Log("[hpb] sun: falloff map %s\n", flat ? "flat" : "NOT LOADED");
#endif
			iTexture* flat2 = tm->Create1D("hpb_flat_falloff.tga", false);
			if (flat2) m_sun->SetSpotFalloffMap(flat2);
			Log("[hpb] sun: spot falloff map %s\n", flat2 ? "flat" : "NOT LOADED");
		}
	}
	// light looks along its local -Z (as cameras): build the rotation from the direction
	cVector3f up = fabsf(dir.y) > 0.95f ? cVector3f(1, 0, 0) : cVector3f(0, 1, 0);
	cVector3f right = cMath::Vector3Normalize(cMath::Vector3Cross(dir, up));
	up = cMath::Vector3Cross(right, dir);
	cMatrixf m(right.x, up.x, -dir.x, pos.x,
			   right.y, up.y, -dir.y, pos.y,
			   right.z, up.z, -dir.z, pos.z,
			   0, 0, 0, 1);
	m_sun->SetMatrix(m);
	m_sun->SetFOV(2.0f * atanf(r / dist) * 1.15f);
	m_sun->SetAspect(1.0f);
	// the light volume is closed just behind the scene: the deferred renderer draws the back faces of the volume
	// when the camera is inside it, and a back face past the camera's far plane lights nothing (see fit_far)
	m_sun->SetRadius(dist + r * 1.05f);
	m_sun->SetNearClipPlane(cMath::Max(dist - reach * 1.05f, 0.1f));
	m_sun_c[0] = center.x; m_sun_c[1] = center.y; m_sun_c[2] = center.z; m_sun_r = r;
	m_sun->SetDiffuseColor(cColor(m_sun_color[0], m_sun_color[1], m_sun_color[2], 1.0f));
	static float s_logged_r = -1;
	if (fabsf(r - s_logged_r) > 0.5f)
	{
		s_logged_r = r;
		Log("[hpb] sun: bounds (%.1f %.1f %.1f)-(%.1f %.1f %.1f) r %.1f dist %.1f fov %.1f deg, colour %.2f %.2f %.2f\n",
		mn.x, mn.y, mn.z, mx.x, mx.y, mx.z, r, dist, cMath::ToDeg(m_sun->GetFOV()), m_sun_color[0], m_sun_color[1], m_sun_color[2]);
	}
	fit_far();
}

// HPL2 lights a pixel by rasterising the light's volume; with the camera inside the volume of the sun it draws the
// back faces, which lie beyond the scene. If they are past the far plane (a Blender camera often ends at 100 m)
// they are clipped and only a patch of the scene gets the sun. The far plane is pushed out to cover the sun's
// sphere; Blender's value is kept when it is larger.
void CHpbBridge::fit_far()
{
	if (!m_camera) return;
	float f = m_cam_far;
	if (m_sun_on && m_sun)
	{
		// every corner of the sun's volume: seen from inside, its far corners lie well past the scene
		cFrustum* fr = m_sun->GetFrustum();
		cVector3f cam = m_camera->GetPosition();
		float need = 0;
		for (int i = 0; i < 8; ++i) need = cMath::Max(need, cMath::Vector3Dist(cam, fr->GetVertex(i)));
		need = need * 1.05f + 1.0f;
		if (need > f) f = need;
	}
	if (fabsf(m_camera->GetFarClipPlane() - f) > 0.01f) m_camera->SetFarClipPlane(f);
}

// The deferred renderer of HPL2 clears its light accumulation buffer with the clear colour and adds every light
// on top of it, so a clear colour lifts the whole picture (a grey veil). The clear colour stays black and the
// background is a sky box of that colour (white cube faces written by the host, tinted by SetSkyBoxColor), drawn
// only where there is no geometry. A level of the game keeps its own sky box.
void CHpbBridge::update_background()
{
	m_viewport->GetRenderSettings()->mClearColor = cColor(0, 0, 0, 1);
	if (!m_world || m_world_is_map) return;
	bool on = m_bg[0] > 0 || m_bg[1] > 0 || m_bg[2] > 0;
	if (on && !m_world->GetSkyBoxTexture() && !m_args.data_dir.empty())
	{
		iTexture* t = m_engine->GetResources()->GetTextureManager()->CreateCubeMap("hpb_sky", false);
		if (t) m_world->SetSkyBox(t, true);
	}
	m_world->SetSkyBoxColor(cColor(m_bg[0], m_bg[1], m_bg[2], 1));
	m_world->SetSkyBoxActive(on && m_world->GetSkyBoxTexture() != 0);
}

// --- the command loop ------------------------------------------------------------------------------

void CHpbBridge::poll()
{
	hpb_server::message* m;
	while ((m = m_srv.pop()) != 0)
	{
		dispatch(m);
		hpb_server::free_message(m);
	}
}

bool CHpbBridge::wants_render() const
{
	return m_frame.active;
}

void CHpbBridge::reply_ok(int id)
{
	if (id < 0) return;
	hpb_json_writer w;
	w.i("id", id).b("ok", true);
	reply(w);
}

void CHpbBridge::reply_error(int id, const char* text)
{
	Error("[hpb] %s\n", text);
	if (id < 0) return;
	hpb_json_writer w;
	w.i("id", id).b("ok", false).s("error", text);
	reply(w);
}

void CHpbBridge::dispatch(hpb_server::message* m)
{
	hpb_json j;
	if (!j.parse(m->json)) { reply_error(-1, "bad json"); return; }
	const char* cmd = j.str("cmd");
	int id = j.has("id") ? int(j.num("id")) : -1;

	if		(!strcmp(cmd, "hello"))			cmd_hello(id);
	else if (!strcmp(cmd, "status"))		cmd_status(id);
	else if (!strcmp(cmd, "stage"))			cmd_stage(id, j.str("level"));
	else if (!strcmp(cmd, "camera"))		{ cmd_camera(j); reply_ok(id); }
	else if (!strcmp(cmd, "env"))			cmd_env(id, j);
	else if (!strcmp(cmd, "frame"))			cmd_frame(id, j);
	else if (!strcmp(cmd, "object.put"))	cmd_object_put(id, j, m->data, m->data_size);
	else if (!strcmp(cmd, "object.xform"))	cmd_object_xform(id, j);
	else if (!strcmp(cmd, "object.remove"))	cmd_object_remove(id, (unsigned int)j.num("oid"));
	else if (!strcmp(cmd, "light.put"))		cmd_light_put(id, j);
	else if (!strcmp(cmd, "light.remove"))	cmd_light_remove(id, (unsigned int)j.num("lid"));
	else if (!strcmp(cmd, "sun"))			cmd_sun(id, j);
	else if (!strcmp(cmd, "scene.clear"))	{ clear_scene(); update_sun(); reply_ok(id); }
	else if (!strcmp(cmd, "rescan"))
	{
		if (!m_args.data_dir.empty())
			m_engine->GetResources()->AddResourceDir(cString::To16Char(m_args.data_dir), true);
		reply_ok(id);
	}
	else if (!strcmp(cmd, "quit"))			{ reply_ok(id); m_quit = true; }
	else
	{
		char t[160]; sprintf(t, "unknown command '%.100s'", cmd);
		reply_error(id, t);
	}
}

void CHpbBridge::cmd_hello(int id)
{
	hpb_json_writer w;
	w.i("id", id).b("ok", true).s("engine", exhibit_name()).i("proto", HPB_PROTO_VERSION)
	 .s("renderer", "deferred").s("level", m_level.c_str());
	cVector2l scr = m_engine->GetGraphics()->GetLowLevel()->GetScreenSizeInt();
	float s[2] = { (float)scr.x, (float)scr.y };
	w.nums("screen", s, 2);
	std::vector<std::string> maps;
	list_maps(maps);
	w.begin_arr("levels");
	for (size_t i = 0; i < maps.size(); ++i) w.item(maps[i].c_str());
	w.end_arr();
	reply(w);
}

void CHpbBridge::cmd_status(int id)
{
	hpb_json_writer w;
	w.i("id", id).b("ok", true).s("level", m_level.c_str()).b("level_ready", true)
	 .i("frame", (int)m_frame_no).i("objects", (int)m_objects.size()).i("lights", (int)m_lights.size())
	 .i("w", m_fb_w).i("h", m_fb_h);
	cVector3f mn, mx;
	bool have = scene_bounds(mn, mx);
	if (m_world_is_map && m_world)
	{
		// a game map: bounds of its static geometry
		cMeshEntityIterator it = m_world->GetStaticMeshEntityIterator();
		while (it.HasNext())
		{
			cBoundingVolume* bv = it.Next()->GetBoundingVolume();
			if (!bv) continue;
			cVector3f a = bv->GetMin(), b = bv->GetMax();
			if (!have) { mn = a; mx = b; have = true; continue; }
			mn.x = cMath::Min(mn.x, a.x); mn.y = cMath::Min(mn.y, a.y); mn.z = cMath::Min(mn.z, a.z);
			mx.x = cMath::Max(mx.x, b.x); mx.y = cMath::Max(mx.y, b.y); mx.z = cMath::Max(mx.z, b.z);
		}
	}
	if (have)
	{
		float b[6] = { mn.x, mn.y, mn.z, mx.x, mx.y, mx.z };
		w.nums("bbox", b, 6);
	}
	reply(w);
}

void CHpbBridge::cmd_stage(int id, const char* level)
{
	std::string want = level ? level : "";
	if (want == m_level) { reply_ok(id); return; }
	if (want.empty())
	{
		set_world(m_engine->GetScene()->CreateWorld("hpb_scene"), false, "");
		reply_ok(id);
		return;
	}
	Log("[hpb] loading map '%s'\n", want.c_str());
	// entities of the game (props, enemies, scripts) have no loaders without the game module: skipped by the engine
	cWorld* w = m_engine->GetScene()->LoadWorld(want, eWorldLoadFlag_NoGameEntities);
	if (!w)
	{
		char t[400]; sprintf(t, "can't load map '%.300s'", want.c_str());
		reply_error(id, t);
		return;
	}
	set_world(w, true, want);
	reply_ok(id);
}

void CHpbBridge::cmd_camera(const hpb_json& j)
{
	float pos[3] = { 0, 2, 5 }, dir[3] = { 0, 0, -1 }, up[3] = { 0, 1, 0 };
	j.arr("pos", pos, 3); j.arr("dir", dir, 3); j.arr("up", up, 3);
	cVector3f f = cMath::Vector3Normalize(cVector3f(dir[0], dir[1], dir[2]));
	cVector3f u(up[0], up[1], up[2]);
	cVector3f r = cMath::Vector3Normalize(cMath::Vector3Cross(f, u));
	u = cMath::Vector3Cross(r, f);
	// cCamera (eCameraRotateMode_Matrix): view = rotation * translate(-pos); rows: right, up, back
	cMatrixf rot(r.x, r.y, r.z, 0,
				 u.x, u.y, u.z, 0,
				 -f.x, -f.y, -f.z, 0,
				 0, 0, 0, 1);
	m_camera->SetRotationMatrix(rot);
	// another view: the box measured from the last frame no longer applies
	if (cMath::Vector3Dist(m_camera->GetPosition(), cVector3f(pos[0], pos[1], pos[2])) > 0.01f ||
		fabsf(m_cam_f[0] - f.x) + fabsf(m_cam_f[1] - f.y) + fabsf(m_cam_f[2] - f.z) > 1e-4f)
		m_vis_valid = false;
	m_cam_f[0] = f.x; m_cam_f[1] = f.y; m_cam_f[2] = f.z;
	m_cam_r[0] = r.x; m_cam_r[1] = r.y; m_cam_r[2] = r.z;
	m_cam_u[0] = u.x; m_cam_u[1] = u.y; m_cam_u[2] = u.z;
	m_cam_set = true;
	m_camera->SetPosition(cVector3f(pos[0], pos[1], pos[2]));
	if (j.has("fov"))	m_camera->SetFOV(cMath::ToRad((float)j.num("fov")));
	if (j.has("near"))	m_camera->SetNearClipPlane((float)j.num("near"));
	if (j.has("far"))	m_cam_far = (float)j.num("far");
	if (m_sun_on) update_sun();			// the sun's frustum follows the view (calls fit_far)
	else fit_far();
}

void CHpbBridge::cmd_env(int id, const hpb_json& j)
{
	float c[4];
	if (j.arr("background", c, 3) == 3)
	{
		m_bg[0] = c[0]; m_bg[1] = c[1]; m_bg[2] = c[2];
		update_background();
	}
	if (j.arr("ambient", c, 3) == 3)
	{
		Log("[hpb] env: ambient %.3f %.3f %.3f\n", c[0], c[1], c[2]);
		bool on = c[0] > 0 || c[1] > 0 || c[2] > 0;
		if (on && !m_ambient && m_world)
		{
			// ambient light of HPL2 levels is a box light (Add) around the area
			m_ambient = m_world->CreateLightBox("hpb_ambient", false);
			m_ambient->SetBlendFunc(eLightBoxBlendFunc_Add);
			m_ambient->SetSize(cVector3f(100000.0f));
			m_ambient->SetPosition(cVector3f(0, 0, 0));
		}
		if (m_ambient)
		{
			if (on) m_ambient->SetDiffuseColor(cColor(c[0], c[1], c[2], 0));
			else { m_world->DestroyLight(m_ambient); m_ambient = 0; }
		}
	}
	cRenderSettings* rs = m_viewport->GetRenderSettings();
	if (j.has("ssao"))			rs->mbSSAOActive = j.num("ssao") != 0 && m_args.ssao;
	if (j.has("edge_smooth"))	rs->mbUseEdgeSmooth = j.num("edge_smooth") != 0 && m_args.edge_smooth;
	if (j.has("shadows"))		rs->mbRenderShadows = j.num("shadows") != 0;
	if (j.has("reflection"))	rs->mbRenderWorldReflection = j.num("reflection") != 0;
	if (j.has("bloom") && m_bloom) m_bloom->SetActive(j.num("bloom") != 0);
	if (j.has("fog") && m_world)
	{
		float f[2] = { 0, 0 };
		bool on = j.num("fog") != 0;
		Log("[hpb] env: fog %d\n", on ? 1 : 0);
		m_world->SetFogActive(on);
		if (on)
		{
			if (j.arr("fog_range", f, 2) == 2) { m_world->SetFogStart(f[0]); m_world->SetFogEnd(f[1]); }
			if (j.arr("fog_color", c, 4) >= 3) m_world->SetFogColor(cColor(c[0], c[1], c[2], 1));
		}
	}
	reply_ok(id);
}

// --- objects -------------------------------------------------------------------------------------

namespace {
	struct reader
	{
		const unsigned char* p; const unsigned char* end; bool ok;
		reader(const unsigned char* d, unsigned int n) : p(d), end(d + n), ok(true) {}
		unsigned int u32() { if (p + 4 > end) { ok = false; return 0; } unsigned int v; memcpy(&v, p, 4); p += 4; return v; }
		const void* bytes(unsigned int n) { if (n > (unsigned int)(end - p)) { ok = false; return 0; } const void* r = p; p += n; return r; }
	};
}

// payload HPBM (doc/protocol.md): u32 magic, version, submeshes; per submesh: u32 flags, u32 name length + name
// (material file), u32 vertices, u32 indices, float pos[3n], nrm[3n], uv[2n], u32 idx[m]
cMesh* CHpbBridge::build_mesh(const unsigned char* data, unsigned int size, std::string& err)
{
	reader r(data, size);
	if (r.u32() != HPB_MESH_MAGIC) { err = "bad mesh magic"; return 0; }
	if (r.u32() != HPB_MESH_VERSION) { err = "unsupported mesh version"; return 0; }
	unsigned int nsub = r.u32();
	if (!r.ok || nsub == 0 || nsub > 4096) { err = "bad submesh count"; return 0; }

	cResources* res = m_engine->GetResources();
	iLowLevelGraphics* low = m_engine->GetGraphics()->GetLowLevel();
	cMesh* mesh = hplNew(cMesh, (unique_name("hpb_mesh"), _W(""), res->GetMaterialManager(), res->GetAnimationManager()));

	for (unsigned int s = 0; s < nsub; ++s)
	{
		unsigned int flags = r.u32();
		unsigned int name_len = r.u32();
		const char* name = (const char*)r.bytes(name_len);
		unsigned int nv = r.u32(), ni = r.u32();
		if (!r.ok || nv == 0 || ni == 0 || ni % 3) { err = "bad submesh header"; hplDelete(mesh); return 0; }
		const float* pos = (const float*)r.bytes(nv * 12);
		const float* nrm = (const float*)r.bytes(nv * 12);
		const float* uv = (const float*)r.bytes(nv * 8);
		const unsigned int* idx = (const unsigned int*)r.bytes(ni * 4);
		if (!r.ok) { err = "truncated mesh"; hplDelete(mesh); return 0; }
		std::string mat_name(name, name_len);

		// the vertex layout of the game's .msh/.dae meshes: position(4), normal(3), color(4), uv(3), tangent(4)
		iVertexBuffer* vb = low->CreateVertexBuffer(eVertexBufferType_Hardware, eVertexBufferDrawType_Tri,
													eVertexBufferUsageType_Static, nv, ni);
		vb->CreateElementArray(eVertexBufferElement_Position, eVertexBufferElementFormat_Float, 4);
		vb->CreateElementArray(eVertexBufferElement_Normal, eVertexBufferElementFormat_Float, 3);
		vb->CreateElementArray(eVertexBufferElement_Color0, eVertexBufferElementFormat_Float, 4);
		vb->CreateElementArray(eVertexBufferElement_Texture0, eVertexBufferElementFormat_Float, 3);
		for (unsigned int i = 0; i < nv; ++i)
		{
			vb->AddVertexVec3f(eVertexBufferElement_Position, cVector3f(pos[i * 3], pos[i * 3 + 1], pos[i * 3 + 2]));
			vb->AddVertexVec3f(eVertexBufferElement_Normal, cVector3f(nrm[i * 3], nrm[i * 3 + 1], nrm[i * 3 + 2]));
			vb->AddVertexColor(eVertexBufferElement_Color0, cColor(1, 1, 1, 1));
			vb->AddVertexVec3f(eVertexBufferElement_Texture0, cVector3f(uv[i * 2], uv[i * 2 + 1], 0));
		}
		for (unsigned int i = 0; i < ni; ++i) vb->AddIndex(idx[i]);
		vb->Compile(eVertexCompileFlag_CreateTangents);

		char sub_name[32]; sprintf(sub_name, "sub%u", s);
		cSubMesh* sub = mesh->CreateSubMesh(sub_name);
		sub->SetVertexBuffer(vb);
		sub->SetMaterialName(mat_name);
		sub->SetDoubleSided((flags & 1) != 0);
		cMaterial* mat = mat_name.empty() ? 0 : res->GetMaterialManager()->CreateMaterial(mat_name);
		if (!mat)
		{
			Warning("[hpb] material '%s' not found, using hpb_default.mat\n", mat_name.c_str());
			mat = res->GetMaterialManager()->CreateMaterial("hpb_default.mat");
		}
		if (mat) sub->SetMaterial(mat);
		sub->Compile();
	}
	mesh->CompileBonesAndSubMeshes();
	return mesh;
}

void CHpbBridge::cmd_object_put(int id, const hpb_json& j, const unsigned char* data, unsigned int size)
{
	unsigned int oid = (unsigned int)j.num("oid");
	float xf[16];
	if (j.arr("xform", xf, 16) != 16) { reply_error(id, "object.put: no xform"); return; }
	if (!data || !size) { reply_error(id, "object.put: no mesh data"); return; }
	if (j.num("rescan") != 0 && !m_args.data_dir.empty())
		m_engine->GetResources()->AddResourceDir(cString::To16Char(m_args.data_dir), true);

	std::string err;
	cMesh* mesh = build_mesh(data, size, err);
	if (!mesh) { reply_error(id, ("object.put: " + err).c_str()); return; }

	remove_object(oid);
	Object o;
	o.xform = hpb_matrix(xf);
	o.entity = m_world->CreateMeshEntity(unique_name("hpb_obj"), mesh, false);
	o.entity->SetMatrix(o.xform);
	// a mesh of HPL2 casts shadows only with this flag (the map loader sets it from CastShadows)
	o.entity->SetRenderFlagBit(eRenderableFlag_ShadowCaster, j.num("cast", 1) != 0);
	m_objects[oid] = o;
	if (m_sun_on) update_sun();
	reply_ok(id);
}

void CHpbBridge::cmd_object_xform(int id, const hpb_json& j)
{
	unsigned int oid = (unsigned int)j.num("oid");
	float xf[16];
	std::map<unsigned int, Object>::iterator it = m_objects.find(oid);
	if (it == m_objects.end() || j.arr("xform", xf, 16) != 16) { if (id >= 0) reply_error(id, "object.xform: unknown object"); return; }
	it->second.xform = hpb_matrix(xf);
	it->second.entity->SetMatrix(it->second.xform);
	reply_ok(id);
}

void CHpbBridge::cmd_object_remove(int id, unsigned int oid)
{
	remove_object(oid);
	reply_ok(id);
}

// --- lights --------------------------------------------------------------------------------------

void CHpbBridge::cmd_light_put(int id, const hpb_json& j)
{
	unsigned int lid = (unsigned int)j.num("lid");
	std::string type = j.str("type", "point");
	float xf[16], col[4] = { 1, 1, 1, 1 };
	if (j.arr("xform", xf, 16) != 16) { reply_error(id, "light.put: no xform"); return; }
	j.arr("color", col, 4);

	std::map<unsigned int, Light>::iterator it = m_lights.find(lid);
	if (it != m_lights.end() && it->second.type != type) { remove_light(lid); it = m_lights.end(); }
	iLight* L = 0;
	if (it != m_lights.end()) L = it->second.light;
	else
	{
		std::string name = unique_name("hpb_light");
		if (type == "spot")		L = m_world->CreateLightSpot(name, j.str("gobo", ""), false);
		else if (type == "box")	L = m_world->CreateLightBox(name, false);
		else					L = m_world->CreateLightPoint(name, j.str("gobo", ""), false);
		Light rec; rec.light = L; rec.type = type;
		m_lights[lid] = rec;
	}
	if (!L) { reply_error(id, "light.put: can't create light"); return; }

	L->SetMatrix(hpb_matrix(xf));
	L->SetDiffuseColor(cColor(col[0], col[1], col[2], col[3]));		// alpha: specular amount, as in the editor
	L->SetCastShadows(j.num("shadow", 0) != 0);
	if (type == "box")
	{
		float size[3] = { 1, 1, 1 };
		j.arr("size", size, 3);
		cLightBox* B = static_cast<cLightBox*>(L);
		B->SetSize(cVector3f(size[0], size[1], size[2]));
		B->SetBlendFunc(j.num("blend_add", 1) != 0 ? eLightBoxBlendFunc_Add : eLightBoxBlendFunc_Replace);
	}
	else
	{
		L->SetRadius((float)j.num("radius", 5));
		if (type == "spot")
		{
			cLightSpot* S = static_cast<cLightSpot*>(L);
			S->SetFOV((float)j.num("fov", 1.0));
			S->SetAspect((float)j.num("aspect", 1.0));
			S->SetNearClipPlane((float)j.num("near", 0.1));
		}
	}
	reply_ok(id);
}

void CHpbBridge::cmd_light_remove(int id, unsigned int lid)
{
	remove_light(lid);
	reply_ok(id);
}

void CHpbBridge::cmd_sun(int id, const hpb_json& j)
{
	if (j.num("off", 0) != 0) m_sun_on = false;
	else
	{
		m_sun_on = true;
		j.arr("dir", m_sun_dir, 3);
		j.arr("color", m_sun_color, 3);
		m_sun_shadow = j.num("shadow", 1) != 0;
	}
	update_sun();
	if (m_sun) m_sun->SetCastShadows(m_sun_shadow);
	reply_ok(id);
}

// --- frames --------------------------------------------------------------------------------------

void CHpbBridge::destroy_target()
{
	cGraphics* gfx = m_engine->GetGraphics();
	if (m_viewport) m_viewport->SetFrameBuffer(0);
	gfx->GetLowLevel()->SetCurrentFrameBuffer(0);
	if (m_fb) { gfx->DestroyFrameBuffer(m_fb); m_fb = 0; }
	if (m_fb_tex) { gfx->DestroyTexture(m_fb_tex); m_fb_tex = 0; }
	if (m_fb_depth) { gfx->DestoroyDepthStencilBuffer(m_fb_depth); m_fb_depth = 0; }
	m_fb_w = m_fb_h = 0;
}

// the render target of the viewport: a frame buffer of exactly the frame size (as the editors' viewports)
bool CHpbBridge::ensure_target(int w, int h)
{
	if (m_fb && m_fb_w == w && m_fb_h == h) return true;
	destroy_target();
	cGraphics* gfx = m_engine->GetGraphics();
	m_fb_tex = gfx->CreateTexture("hpb_target", eTextureType_Rect, eTextureUsage_RenderTarget);
	m_fb_tex->SetWrapS(eTextureWrap_ClampToEdge);
	m_fb_tex->SetWrapT(eTextureWrap_ClampToEdge);
	m_fb_tex->CreateFromRawData(cVector3l(w, h, 0), ePixelFormat_RGBA, 0);
	m_fb = gfx->CreateFrameBuffer("hpb_target");
	m_fb->SetTexture2D(0, m_fb_tex);
	m_fb_depth = gfx->CreateDepthStencilBuffer(cVector2l(w, h), 24, 8, false);
	m_fb->SetDepthStencilBuffer(m_fb_depth);
	if (!m_fb->CompileAndValidate()) { destroy_target(); return false; }
	m_fb_w = w; m_fb_h = h;
	m_viewport->SetFrameBuffer(m_fb);
	return true;
}

void CHpbBridge::cmd_frame(int id, const hpb_json& j)
{
	cVector2l scr = m_engine->GetGraphics()->GetLowLevel()->GetScreenSizeInt();
	int w = (int)j.num("w", 640), h = (int)j.num("h", 480);
	// the renderer's G-buffers have the window size: larger frames are clamped (the add-on restarts the host bigger)
	if (w > scr.x || h > scr.y)
	{
		float k = cMath::Min((float)scr.x / w, (float)scr.y / h);
		w = (int)(w * k); h = (int)(h * k);
	}
	w = cMath::Max(w, 16); h = cMath::Max(h, 16);
	if (!ensure_target(w, h)) { reply_error(id, "can't create the render target"); return; }
	m_camera->SetAspect((float)w / (float)h);
	m_frame.active = true;
	m_frame.id = id;
	m_frame.w = w; m_frame.h = h;
	m_frame.frames_left = cMath::Max((int)j.num("settle", 1), 1);
	m_frame.linear = j.num("linear", 0) != 0;
	m_frame.t_start = cPlatform::GetApplicationTime();
	m_viewport->SetVisible(true);
}

// The box of the world points the last frame showed, from the linear depth in the G-buffer (32-bit G-buffer:
// depth/far packed in RGB, see helper_float_packing.glsl). The sun's shadow map then covers only that box: the
// next settle frame (F12 renders several) or viewport frame gets shadows fitted to the view.
void CHpbBridge::measure_visible()
{
	if (!m_cam_set || !m_camera || !m_sun_on) return;
	cRendererDeferred* rd = static_cast<cRendererDeferred*>(m_engine->GetGraphics()->GetRenderer(eRenderer_Main));
	iTexture* t = rd ? rd->GetGbufferTexture(2) : 0;
	if (!t) return;
	int tw = t->GetWidth(), th = t->GetHeight();
	int w = cMath::Min(m_frame.w, tw), h = cMath::Min(m_frame.h, th);
	if (w < 2 || h < 2) return;
	m_depth_buf.resize((size_t)tw * th * 4);
	GLint prev = 0;
	glGetIntegerv(GL_TEXTURE_BINDING_RECTANGLE_ARB, &prev);	// HPL caches its texture bindings: restore it
	glBindTexture(GL_TEXTURE_RECTANGLE_ARB, static_cast<cSDLTexture*>(t)->GetTextureHandle());
	glPixelStorei(GL_PACK_ALIGNMENT, 1);
	glGetTexImage(GL_TEXTURE_RECTANGLE_ARB, 0, GL_RGBA, GL_UNSIGNED_BYTE, &m_depth_buf[0]);
	glBindTexture(GL_TEXTURE_RECTANGLE_ARB, (GLuint)prev);

	const float far_plane = m_camera->GetFarClipPlane();
	const float ty = tanf(m_camera->GetFOV() * 0.5f), tx = ty * m_camera->GetAspect();
	cVector3f cam = m_camera->GetPosition();
	cVector3f f(m_cam_f[0], m_cam_f[1], m_cam_f[2]), rt(m_cam_r[0], m_cam_r[1], m_cam_r[2]), up(m_cam_u[0], m_cam_u[1], m_cam_u[2]);
	cVector3f mn(1e30f, 1e30f, 1e30f), mx(-1e30f, -1e30f, -1e30f);
	int n = 0;
	const int sx = cMath::Max(1, w / 192), sy = cMath::Max(1, h / 108);
	for (int y = sy / 2; y < h; y += sy)
		for (int x = sx / 2; x < w; x += sx)
		{
			const unsigned char* p = &m_depth_buf[((size_t)y * tw + x) * 4];
			float d = p[0] / 255.0f + p[1] / (255.0f * 255.0f) + p[2] / (255.0f * 255.0f * 255.0f);
			if (d <= 1e-5f || d >= 0.999f) continue;				// nothing drawn there (sky, cleared)
			float z = d * far_plane;
			float nx = (x + 0.5f) / w * 2.0f - 1.0f, ny = (y + 0.5f) / h * 2.0f - 1.0f;
			cVector3f q = cam + (f + rt * (nx * tx) + up * (ny * ty)) * z;
			mn.x = cMath::Min(mn.x, q.x); mn.y = cMath::Min(mn.y, q.y); mn.z = cMath::Min(mn.z, q.z);
			mx.x = cMath::Max(mx.x, q.x); mx.y = cMath::Max(mx.y, q.y); mx.z = cMath::Max(mx.z, q.z);
			++n;
		}
	if (n < 16) return;
	m_vis_valid = true;
	m_vis_mn[0] = mn.x; m_vis_mn[1] = mn.y; m_vis_mn[2] = mn.z;
	m_vis_mx[0] = mx.x; m_vis_mx[1] = mx.y; m_vis_mx[2] = mx.z;
	update_sun();
}

void CHpbBridge::after_render()
{
	if (!m_frame.active) return;
	measure_visible();
	++m_frame_no;
	if (--m_frame.frames_left > 0) return;
	grab_and_reply();
	m_frame.active = false;
	m_viewport->SetVisible(false);
}

void CHpbBridge::grab_and_reply()
{
	int w = m_frame.w, h = m_frame.h;
	float* dst = m_shm.begin((unsigned)w, (unsigned)h);
	if (!dst) { reply_error(m_frame.id, "shared memory: can't map the frame"); return; }

	iLowLevelGraphics* low = m_engine->GetGraphics()->GetLowLevel();
	low->SetCurrentFrameBuffer(m_fb);
	glPixelStorei(GL_PACK_ALIGNMENT, 4);
	glReadBuffer(GL_COLOR_ATTACHMENT0_EXT);
	glReadPixels(0, 0, w, h, GL_RGBA, GL_FLOAT, dst);	// rows bottom-up, as Blender textures
	low->SetCurrentFrameBuffer(0);

	const int n = w * h;
	for (int i = 0; i < n; ++i)
	{
		float* p = dst + i * 4;
		if (m_frame.linear) { p[0] = srgb_to_linear(p[0]); p[1] = srgb_to_linear(p[1]); p[2] = srgb_to_linear(p[2]); }
		p[3] = 1.0f;
	}
	float ms = (float)(cPlatform::GetApplicationTime() - m_frame.t_start);
	unsigned int buf = m_shm.end(ms);

	hpb_json_writer wr;
	wr.i("id", m_frame.id).b("ok", true).s("shm", m_shm.name()).i("buf", (int)buf)
	  .i("w", w).i("h", h).i("seq", (int)m_shm.seq()).n("ms", ms);
	reply(wr);
}

// --- maps of the game (cwd = game folder) -----------------------------------------------------------

static void scan_maps(const std::string& dir, const std::string& rel, std::vector<std::string>& out, int depth)
{
	if (depth > 4) return;
#ifdef _WIN32
	WIN32_FIND_DATAA fd;
	HANDLE h = FindFirstFileA((dir + "\\*").c_str(), &fd);
	if (h == INVALID_HANDLE_VALUE) return;
	do
	{
		std::string n = fd.cFileName;
		if (n == "." || n == "..") continue;
		if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) scan_maps(dir + "\\" + n, rel + n + "/", out, depth + 1);
		else if (n.size() > 4 && cString::ToLowerCase(n.substr(n.size() - 4)) == ".map") out.push_back(rel + n);
	} while (FindNextFileA(h, &fd));
	FindClose(h);
#else
	DIR* d = opendir(dir.c_str());
	if (!d) return;
	struct dirent* e;
	while ((e = readdir(d)) != 0)
	{
		std::string n = e->d_name;
		if (n == "." || n == "..") continue;
		std::string full = dir + "/" + n;
		struct stat st;
		if (stat(full.c_str(), &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) scan_maps(full, rel + n + "/", out, depth + 1);
		else if (n.size() > 4 && cString::ToLowerCase(n.substr(n.size() - 4)) == ".map") out.push_back(rel + n);
	}
	closedir(d);
#endif
}

void CHpbBridge::list_maps(std::vector<std::string>& out)
{
	scan_maps("maps", "maps/", out, 0);
}
