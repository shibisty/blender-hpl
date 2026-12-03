// hplBridge for HPL1 (Penumbra: Overture): the original forward renderer of HPL1 (Cg programs, stencil shadow
// volumes) draws the Blender scene; frames go to shared memory. Protocol: doc/protocol.md (the same as HPL2).
//
//   hplBridge -hpb_port 47011 -hpb_data <scene dir> [-hpb_w 1920 -hpb_h 1080] [-hpb_show] [-hpb_log file]
//             [-hpb_material_quality 0..4] [-hpb_shadow_quality 0..2]
//
// Started by the add-on in the game folder (cwd): resources.cfg of Penumbra lists its resource folders.
// The engine is not modified. Differences from the HPL2 host, all forced by HPL1:
//   - HPL1 draws into the window and sizes everything (light scissor rects, post effects) by the window: the frame is
//     rendered at the window size into our frame buffer object bound around cScene::Render, with the aspect of the
//     requested frame, then resampled to the requested size;
//   - cCamera3D has only Euler angles: the camera direction becomes yaw/pitch/roll;
//   - no box lights: ambient is cRenderer3D::SetAmbientColor; the sun is a far spot light, as in HPL2.
#include "hpl.h"
#include "impl/SDLGameSetup.h"

#include <GL/GLee.h>
#include <SDL/SDL.h>
#include <SDL/SDL_syswm.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <map>
#include <string>
#include <vector>

#include "hpb_server.h"
#include "hpb_frame_shm.h"
#include "hpb_json.h"

#ifdef _WIN32
#include <windows.h>
#endif

using namespace hpl;

#ifndef HPB_EXHIBIT
#define HPB_EXHIBIT "hpl1"
#endif

// ---------------------------------------------------------------------------------------------------

struct CHpbArgs1
{
	unsigned short port;
	int screen_w, screen_h;
	bool show_window;
	std::string data_dir, resources_cfg, log_file;
	int material_quality, shadow_quality;

	CHpbArgs1() : port(47011), screen_w(1920), screen_h(1080), show_window(false),
				  resources_cfg("resources.cfg"), log_file("hpb_hpl1.log"),
				  material_quality(eMaterialQuality_VeryHigh), shadow_quality(2) {}

	void parse(const std::string& cmdline)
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
			else if (k == "-hpb_material_quality")	{ material_quality = atoi(v); ++i; }
			else if (k == "-hpb_shadow_quality")	{ shadow_quality = atoi(v); ++i; }
		}
	}
};

static float srgb_to_linear(float c)
{
	if (c <= 0.04045f) return c / 12.92f;
	return powf((c + 0.055f) / 1.055f, 2.4f);
}

static cMatrixf to_matrix(const float* m)
{
	return cMatrixf(m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7],
					m[8], m[9], m[10], m[11], m[12], m[13], m[14], m[15]);
}

// ---------------------------------------------------------------------------------------------------

class CHpbBridge1
{
public:
	CHpbBridge1(cGame* game, const CHpbArgs1& args);
	~CHpbBridge1();

	void	poll();
	bool	wants_render() const { return m_frame.active; }
	void	begin_frame();			// before cScene::Render: our frame buffer object
	void	end_frame();			// after: count, grab, reply
	bool	quit() const { return m_quit; }

private:
	struct Object { cMeshEntity* entity; };
	struct Light { iLight3D* light; std::string type; };
	struct FrameReq { bool active; int id, w, h, frames_left; bool linear; unsigned long t_start; };

	cGame*			m_game;
	CHpbArgs1		m_args;
	hpb_server		m_srv;
	hpb_frame_shm	m_shm;
	bool			m_quit;

	cWorld3D*		m_world;
	std::string		m_level;
	cCamera3D*		m_camera;
	std::map<unsigned int, Object>	m_objects;
	std::map<unsigned int, Light>	m_lights;
	cLight3DSpot*	m_sun;
	float			m_sun_dir[3], m_sun_color[3];
	bool			m_sun_on;
	unsigned int	m_name_seq, m_frame_no;
	FrameReq		m_frame;

	GLuint			m_fbo, m_fbo_color, m_fbo_depth;
	int				m_fbo_w, m_fbo_h;
	std::vector<float> m_full;

	void	dispatch(hpb_server::message* m);
	void	reply(hpb_json_writer& w) { m_srv.send_line(w.line()); }
	void	reply_ok(int id) { if (id < 0) return; hpb_json_writer w; w.i("id", id).b("ok", true); reply(w); }
	void	reply_error(int id, const char* text)
	{
		Error("[hpb] %s\n", text);
		if (id < 0) return;
		hpb_json_writer w; w.i("id", id).b("ok", false).s("error", text); reply(w);
	}
	std::string unique_name(const char* p) { char n[64]; sprintf(n, "%s_%u", p, ++m_name_seq); return n; }
	unsigned int	m_rescans;
	unsigned int	m_shadow_idx_cap;	// size of the renderer's temp index array for shadow volumes
	void	rescan_data();

	void	set_world(cWorld3D* w, const std::string& level);
	void	clear_scene();
	void	remove_object(unsigned int oid);
	void	remove_light(unsigned int lid);
	bool	scene_bounds(cVector3f& mn, cVector3f& mx);
	void	update_sun();
	cMesh*	build_mesh(const unsigned char* data, unsigned int size, std::string& err);
	void	reserve_shadow_indices(unsigned int edges, unsigned int tris);
	void	cmd_hello(int id);
	void	cmd_status(int id);
	void	cmd_camera(const hpb_json& j);
	void	cmd_env(int id, const hpb_json& j);
	void	cmd_frame(int id, const hpb_json& j);
	void	cmd_object_put(int id, const hpb_json& j, const unsigned char* data, unsigned int size);
	void	cmd_light_put(int id, const hpb_json& j);
	bool	ensure_fbo();
	void	grab_and_reply();
};

CHpbBridge1::CHpbBridge1(cGame* game, const CHpbArgs1& args)
	: m_game(game), m_args(args), m_quit(false), m_world(0), m_camera(0), m_sun(0),
	  m_sun_on(false), m_name_seq(0), m_frame_no(0), m_rescans(0), m_shadow_idx_cap(60000), m_fbo(0), m_fbo_color(0), m_fbo_depth(0), m_fbo_w(0), m_fbo_h(0)
{
	m_frame.active = false;
	m_sun_dir[0] = 0; m_sun_dir[1] = -1; m_sun_dir[2] = 0;
	m_sun_color[0] = m_sun_color[1] = m_sun_color[2] = 1;
	char prefix[64]; sprintf(prefix, "hpb_%u", (unsigned)args.port);
	m_shm.set_prefix(prefix);

	cScene* scene = m_game->GetScene();
	m_camera = scene->CreateCamera3D(eCameraMoveMode_Fly);
	m_camera->SetRotateMode(eCameraRotateMode_EulerAngles);
	m_camera->SetNearClipPlane(0.05f);
	m_camera->SetFarClipPlane(500.0f);
	m_camera->SetFOV(cMath::ToRad(60.0f));
	scene->SetCamera(m_camera);
	scene->SetCameraIsListener(false);
	set_world(scene->CreateWorld3D("hpb_scene"), "");

	if (m_srv.start(args.port))	Log("[hpb] listening on 127.0.0.1:%u\n", (unsigned)args.port);
	else						Error("[hpb] can't listen on 127.0.0.1:%u\n", (unsigned)args.port);
}

CHpbBridge1::~CHpbBridge1()
{
	m_srv.stop();
	clear_scene();
	if (m_fbo) { glDeleteFramebuffersEXT(1, &m_fbo); glDeleteRenderbuffersEXT(1, &m_fbo_color); glDeleteRenderbuffersEXT(1, &m_fbo_depth); }
}

void CHpbBridge1::set_world(cWorld3D* w, const std::string& level)
{
	clear_scene();
	cScene* scene = m_game->GetScene();
	cWorld3D* old = m_world;
	m_world = w;
	m_level = level;
	scene->SetWorld3D(m_world);
	if (old) scene->DestroyWorld3D(old);
	update_sun();
}

void CHpbBridge1::clear_scene()
{
	while (!m_objects.empty()) remove_object(m_objects.begin()->first);
	while (!m_lights.empty()) remove_light(m_lights.begin()->first);
	if (m_world && m_sun) m_world->DestroyLight(m_sun);
	m_sun = 0;
}

void CHpbBridge1::remove_object(unsigned int oid)
{
	std::map<unsigned int, Object>::iterator it = m_objects.find(oid);
	if (it == m_objects.end()) return;
	if (m_world && it->second.entity) m_world->DestroyMeshEntity(it->second.entity);
	m_objects.erase(it);
}

void CHpbBridge1::remove_light(unsigned int lid)
{
	std::map<unsigned int, Light>::iterator it = m_lights.find(lid);
	if (it == m_lights.end()) return;
	if (m_world && it->second.light) m_world->DestroyLight(it->second.light);
	m_lights.erase(it);
}

bool CHpbBridge1::scene_bounds(cVector3f& mn, cVector3f& mx)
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

void CHpbBridge1::update_sun()
{
	if (!m_world) return;
	if (!m_sun_on) { if (m_sun) { m_world->DestroyLight(m_sun); m_sun = 0; } return; }
	cVector3f mn(-10, -10, -10), mx(10, 10, 10);
	scene_bounds(mn, mx);
	cVector3f center = (mn + mx) * 0.5f;
	float r = cMath::Max(cMath::Vector3Dist(mn, mx) * 0.5f, 5.0f);
	cVector3f dir = cMath::Vector3Normalize(cVector3f(m_sun_dir[0], m_sun_dir[1], m_sun_dir[2]));
	float dist = r * 4.0f;
	cVector3f pos = center - dir * dist;
	if (!m_sun)
	{
		m_sun = m_world->CreateLightSpot("hpb_sun", m_args.data_dir.empty() ? "" : "hpb_sun_spot.tga");
		m_sun->SetCastShadows(true);
		if (!m_args.data_dir.empty())
		{
			iTexture* fall = m_game->GetResources()->GetTextureManager()->Create1D("hpb_flat_falloff.tga", false);
			if (fall) m_sun->SetFalloffMap(fall);
		}
	}
	cVector3f up = fabsf(dir.y) > 0.95f ? cVector3f(1, 0, 0) : cVector3f(0, 1, 0);
	cVector3f right = cMath::Vector3Normalize(cMath::Vector3Cross(dir, up));
	up = cMath::Vector3Cross(right, dir);
	m_sun->SetMatrix(cMatrixf(right.x, up.x, -dir.x, pos.x,
							  right.y, up.y, -dir.y, pos.y,
							  right.z, up.z, -dir.z, pos.z,
							  0, 0, 0, 1));
	m_sun->SetFOV(2.0f * atanf(r / dist) * 1.15f);
	m_sun->SetAspect(1.0f);
	m_sun->SetFarAttenuation(dist + r * 2.0f);
	m_sun->SetDiffuseColor(cColor(m_sun_color[0], m_sun_color[1], m_sun_color[2], 1.0f));
}

// cFileSearcher of HPL1 skips a folder it has already added (HPL2 rescans it): the scene folder written by the
// add-on is added again under another spelling of the same path ("dir/.", "dir/./.", ...)
void CHpbBridge1::rescan_data()
{
	if (m_args.data_dir.empty()) return;
	std::string path = m_args.data_dir;
	for (unsigned int i = 0; i <= m_rescans; ++i) path += "/.";
	++m_rescans;
	m_game->GetResources()->AddResourceDir(path);
}

// --- commands --------------------------------------------------------------------------------------

void CHpbBridge1::poll()
{
	hpb_server::message* m;
	while ((m = m_srv.pop()) != 0) { dispatch(m); hpb_server::free_message(m); }
}

void CHpbBridge1::dispatch(hpb_server::message* m)
{
	hpb_json j;
	if (!j.parse(m->json)) { reply_error(-1, "bad json"); return; }
	const char* cmd = j.str("cmd");
	int id = j.has("id") ? int(j.num("id")) : -1;

	if		(!strcmp(cmd, "hello"))			cmd_hello(id);
	else if (!strcmp(cmd, "status"))		cmd_status(id);
	else if (!strcmp(cmd, "stage"))
	{
		std::string want = j.str("level");
		if (want == m_level) { reply_ok(id); return; }
		if (want.empty()) { set_world(m_game->GetScene()->CreateWorld3D("hpb_scene"), ""); reply_ok(id); return; }
		Log("[hpb] loading map '%s'\n", want.c_str());
		cWorld3D* w = m_game->GetScene()->LoadWorld3D(want, false, eWorldLoadFlag_NoGameEntities);
		if (!w) { reply_error(id, "can't load map"); return; }
		set_world(w, want);
		reply_ok(id);
	}
	else if (!strcmp(cmd, "camera"))		{ cmd_camera(j); reply_ok(id); }
	else if (!strcmp(cmd, "env"))			cmd_env(id, j);
	else if (!strcmp(cmd, "frame"))			cmd_frame(id, j);
	else if (!strcmp(cmd, "object.put"))	cmd_object_put(id, j, m->data, m->data_size);
	else if (!strcmp(cmd, "object.xform"))
	{
		float xf[16];
		std::map<unsigned int, Object>::iterator it = m_objects.find((unsigned int)j.num("oid"));
		if (it != m_objects.end() && j.arr("xform", xf, 16) == 16) it->second.entity->SetMatrix(to_matrix(xf));
		reply_ok(id);
	}
	else if (!strcmp(cmd, "object.remove"))	{ remove_object((unsigned int)j.num("oid")); reply_ok(id); }
	else if (!strcmp(cmd, "light.put"))		cmd_light_put(id, j);
	else if (!strcmp(cmd, "light.remove"))	{ remove_light((unsigned int)j.num("lid")); reply_ok(id); }
	else if (!strcmp(cmd, "sun"))
	{
		if (j.num("off", 0) != 0) m_sun_on = false;
		else { m_sun_on = true; j.arr("dir", m_sun_dir, 3); j.arr("color", m_sun_color, 3); }
		update_sun();
		if (m_sun) m_sun->SetCastShadows(j.num("shadow", 1) != 0);	// Blender: Sun > Shadow
		reply_ok(id);
	}
	else if (!strcmp(cmd, "scene.clear"))	{ clear_scene(); update_sun(); reply_ok(id); }
	else if (!strcmp(cmd, "rescan"))
	{
		rescan_data();
		reply_ok(id);
	}
	else if (!strcmp(cmd, "quit"))			{ reply_ok(id); m_quit = true; }
	else { char t[160]; sprintf(t, "unknown command '%.100s'", cmd); reply_error(id, t); }
}

void CHpbBridge1::cmd_hello(int id)
{
	hpb_json_writer w;
	w.i("id", id).b("ok", true).s("engine", HPB_EXHIBIT).i("proto", HPB_PROTO_VERSION)
	 .s("renderer", "hpl1").s("level", m_level.c_str());
	cVector2f scr = m_game->GetGraphics()->GetLowLevel()->GetScreenSize();
	float s[2] = { scr.x, scr.y };
	w.nums("screen", s, 2);
	w.begin_arr("levels").end_arr();		// Penumbra maps: maps/*.dae, chosen by path
	reply(w);
}

void CHpbBridge1::cmd_status(int id)
{
	hpb_json_writer w;
	w.i("id", id).b("ok", true).s("level", m_level.c_str()).b("level_ready", true)
	 .i("frame", (int)m_frame_no).i("objects", (int)m_objects.size()).i("lights", (int)m_lights.size());
	cVector3f mn, mx;
	bool have = scene_bounds(mn, mx);
	if (!m_level.empty() && m_world)
	{
		cMeshEntityIterator it = m_world->GetMeshEntityIterator();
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
	if (have) { float b[6] = { mn.x, mn.y, mn.z, mx.x, mx.y, mx.z }; w.nums("bbox", b, 6); }
	reply(w);
}

// cCamera3D: view = Rz(-roll) * Rx(-pitch) * Ry(-yaw) * T(-pos); the camera looks along its -Z
void CHpbBridge1::cmd_camera(const hpb_json& j)
{
	float pos[3] = { 0, 2, 5 }, dir[3] = { 0, 0, -1 }, up[3] = { 0, 1, 0 };
	j.arr("pos", pos, 3); j.arr("dir", dir, 3); j.arr("up", up, 3);
	cVector3f f = cMath::Vector3Normalize(cVector3f(dir[0], dir[1], dir[2]));
	float pitch = asinf(cMath::Clamp(f.y, -1.0f, 1.0f));
	float yaw = atan2f(-f.x, -f.z);
	cVector3f u0(sinf(pitch) * sinf(yaw), cosf(pitch), sinf(pitch) * cosf(yaw));
	cVector3f r0(cosf(yaw), 0, -sinf(yaw));
	cVector3f u = cMath::Vector3Normalize(cVector3f(up[0], up[1], up[2]));
	float roll = atan2f(-cMath::Vector3Dot(u, r0), cMath::Vector3Dot(u, u0));
	m_camera->SetPosition(cVector3f(pos[0], pos[1], pos[2]));
	m_camera->SetYaw(yaw);
	m_camera->SetPitch(pitch);
	m_camera->SetRoll(roll);
	if (j.has("fov"))	m_camera->SetFOV(cMath::ToRad((float)j.num("fov")));
	if (j.has("near"))	m_camera->SetNearClipPlane((float)j.num("near"));
	if (j.has("far"))	m_camera->SetFarClipPlane((float)j.num("far"));
}

void CHpbBridge1::cmd_env(int id, const hpb_json& j)
{
	cRenderer3D* r = m_game->GetGraphics()->GetRenderer3D();
	float c[4];
	if (j.arr("background", c, 3) == 3)
	{
		r->SetSkyBoxActive(false);
		m_game->GetGraphics()->GetLowLevel()->SetClearColor(cColor(c[0], c[1], c[2], 1));
	}
	if (j.arr("ambient", c, 3) == 3) r->SetAmbientColor(cColor(c[0], c[1], c[2], 1));
	if (j.has("shadows")) r->SetShowShadows(j.num("shadows") != 0 ? eRendererShowShadows_All : eRendererShowShadows_None);
	if (j.has("bloom")) m_game->GetGraphics()->GetRendererPostEffects()->SetBloomActive(j.num("bloom") != 0);
	if (j.has("fog"))
	{
		bool on = j.num("fog") != 0;
		r->SetFogActive(on);
		float f[2];
		if (on && j.arr("fog_range", f, 2) == 2) { r->SetFogStart(f[0]); r->SetFogEnd(f[1]); }
		if (on && j.arr("fog_color", c, 4) >= 3) r->SetFogColor(cColor(c[0], c[1], c[2], 1));
	}
	reply_ok(id);
}

// The shadow volume of a submesh is built in cRenderSettings::mpTempIndexArray, a fixed array of 60000 indices
// (cRenderer3D): enough for Penumbra's meshes, not for a scanned or CAD-like submesh - iLight3D::RenderShadow writes
// past its end. Worst case: 6 indices per silhouette edge plus front and back caps (6 per triangle).
void CHpbBridge1::reserve_shadow_indices(unsigned int edges, unsigned int tris)
{
	unsigned int need = edges * 6 + tris * 6 + 64;
	if (need <= m_shadow_idx_cap) return;
	cRenderSettings* rs = m_game->GetGraphics()->GetRenderer3D()->GetRenderSettings();
	unsigned int cap = need + need / 4;
	unsigned int* arr = hplNewArray(unsigned int, cap);
	hplDeleteArray(rs->mpTempIndexArray);			// the renderer frees the current one in its destructor
	rs->mpTempIndexArray = arr;
	m_shadow_idx_cap = cap;
}

cMesh* CHpbBridge1::build_mesh(const unsigned char* data, unsigned int size, std::string& err)
{
	const unsigned char* p = data; const unsigned char* end = data + size;
	#define RD_U32(v) do { if (p + 4 > end) { err = "truncated mesh"; return 0; } memcpy(&(v), p, 4); p += 4; } while (0)
	unsigned int magic, ver, nsub;
	RD_U32(magic); RD_U32(ver); RD_U32(nsub);
	if (magic != HPB_MESH_MAGIC || ver != HPB_MESH_VERSION || nsub == 0 || nsub > 4096) { err = "bad mesh header"; return 0; }

	cResources* res = m_game->GetResources();
	iLowLevelGraphics* low = m_game->GetGraphics()->GetLowLevel();
	cMesh* mesh = hplNew(cMesh, (unique_name("hpb_mesh"), res->GetMaterialManager(), res->GetAnimationManager()));
	for (unsigned int s = 0; s < nsub; ++s)
	{
		unsigned int flags, name_len, nv, ni;
		RD_U32(flags); RD_U32(name_len);
		if ((unsigned int)(end - p) < name_len) { err = "truncated mesh"; hplDelete(mesh); return 0; }
		std::string mat_name((const char*)p, name_len); p += name_len;
		RD_U32(nv); RD_U32(ni);
		if (!nv || !ni || ni % 3 || (unsigned long long)(end - p) < (unsigned long long)nv * 32 + (unsigned long long)ni * 4)
		{ err = "bad submesh"; hplDelete(mesh); return 0; }
		const float* pos = (const float*)p; p += nv * 12;
		const float* nrm = (const float*)p; p += nv * 12;
		const float* uv = (const float*)p; p += nv * 8;
		const unsigned int* idx = (const unsigned int*)p; p += ni * 4;

		// the layout of the Collada loader of HPL1: position, normal, uv, colour, tangent (Texture1)
		iVertexBuffer* vb = low->CreateVertexBuffer(eVertexFlag_Position | eVertexFlag_Normal | eVertexFlag_Texture0 |
													eVertexFlag_Color0 | eVertexFlag_Texture1,
													eVertexBufferDrawType_Tri, eVertexBufferUsageType_Static, nv, ni);
		for (unsigned int i = 0; i < nv; ++i)
		{
			vb->AddVertex(eVertexFlag_Position, cVector3f(pos[i * 3], pos[i * 3 + 1], pos[i * 3 + 2]));
			vb->AddVertex(eVertexFlag_Normal, cVector3f(nrm[i * 3], nrm[i * 3 + 1], nrm[i * 3 + 2]));
			vb->AddVertex(eVertexFlag_Texture0, cVector3f(uv[i * 2], uv[i * 2 + 1], 0));
			vb->AddColor(eVertexFlag_Color0, cColor(1, 1));
		}
		for (unsigned int i = 0; i < ni; ++i) vb->AddIndex(idx[i]);
		vb->Compile(eVertexCompileFlag_CreateTangents);
		vb->CreateShadowDouble(true);			// stencil shadow volumes

		char sub_name[32]; sprintf(sub_name, "sub%u", s);
		cSubMesh* sub = mesh->CreateSubMesh(sub_name);
		sub->SetVertexBuffer(vb);
		iMaterial* mat = res->GetMaterialManager()->CreateMaterial(mat_name);
		if (!mat) mat = res->GetMaterialManager()->CreateMaterial("hpb_default.mat");
		if (mat) sub->SetMaterial(mat);
		const int stride = kvVertexElements[cMath::Log2ToInt(eVertexFlag_Position)];
		cMath::CreateTriangleData(*sub->GetTriangleVecPtr(), vb->GetIndices(), vb->GetIndexNum(),
								  vb->GetArray(eVertexFlag_Position), stride, vb->GetVertexNum());
		bool double_sided = false;
		cMath::CreateEdges(*sub->GetEdgeVecPtr(), vb->GetIndices(), vb->GetIndexNum(),
						   vb->GetArray(eVertexFlag_Position), stride, vb->GetVertexNum(), &double_sided);
		sub->SetDoubleSided(double_sided || (flags & 1) != 0);
		reserve_shadow_indices((unsigned int)sub->GetEdgeNum(), ni / 3);
		sub->Compile();
	}
	#undef RD_U32
	return mesh;
}

void CHpbBridge1::cmd_object_put(int id, const hpb_json& j, const unsigned char* data, unsigned int size)
{
	unsigned int oid = (unsigned int)j.num("oid");
	float xf[16];
	if (j.arr("xform", xf, 16) != 16 || !data) { reply_error(id, "object.put: no xform or mesh"); return; }
	if (j.num("rescan") != 0) rescan_data();
	std::string err;
	cMesh* mesh = build_mesh(data, size, err);
	if (!mesh) { reply_error(id, ("object.put: " + err).c_str()); return; }
	remove_object(oid);
	Object o;
	o.entity = m_world->CreateMeshEntity(unique_name("hpb_obj"), mesh, true);
	o.entity->SetMatrix(to_matrix(xf));
	// HPL1 lights cast real-time stencil shadows (Penumbra bakes none); a mesh entity casts only when told
	o.entity->SetCastsShadows(j.num("cast", 1) != 0);
	m_objects[oid] = o;
	if (m_sun_on) update_sun();
	reply_ok(id);
}

void CHpbBridge1::cmd_light_put(int id, const hpb_json& j)
{
	unsigned int lid = (unsigned int)j.num("lid");
	std::string type = j.str("type", "point");
	float xf[16], col[4] = { 1, 1, 1, 1 };
	if (j.arr("xform", xf, 16) != 16) { reply_error(id, "light.put: no xform"); return; }
	j.arr("color", col, 4);
	if (type == "box")
	{
		// HPL1 has no box lights: ambient comes from env; an area lamp is skipped
		reply_ok(id);
		return;
	}
	std::map<unsigned int, Light>::iterator it = m_lights.find(lid);
	if (it != m_lights.end() && it->second.type != type) { remove_light(lid); it = m_lights.end(); }
	iLight3D* L = 0;
	if (it != m_lights.end()) L = it->second.light;
	else
	{
		std::string name = unique_name("hpb_light");
		std::string gobo = j.str("gobo", "");
		if (gobo.empty() && !m_args.data_dir.empty()) gobo = "hpb_spot.tga";
		if (type == "spot")	L = m_world->CreateLightSpot(name, gobo);
		else				L = m_world->CreateLightPoint(name);
		Light rec; rec.light = L; rec.type = type;
		m_lights[lid] = rec;
	}
	if (!L) { reply_error(id, "light.put: can't create light"); return; }
	L->SetMatrix(to_matrix(xf));
	L->SetDiffuseColor(cColor(col[0], col[1], col[2], col[3]));
	L->SetCastShadows(j.num("shadow", 0) != 0);
	L->SetFarAttenuation((float)j.num("radius", 5));
	if (type == "spot")
	{
		cLight3DSpot* S = static_cast<cLight3DSpot*>(L);
		S->SetFOV((float)j.num("fov", 1.0));
		S->SetAspect((float)j.num("aspect", 1.0));
		S->SetNearClipPlane((float)j.num("near", 0.1));
	}
	reply_ok(id);
}

// --- frames ----------------------------------------------------------------------------------------

bool CHpbBridge1::ensure_fbo()
{
	cVector2f scr = m_game->GetGraphics()->GetLowLevel()->GetScreenSize();
	int w = (int)scr.x, h = (int)scr.y;
	if (m_fbo && m_fbo_w == w && m_fbo_h == h) return true;
	if (!GLEE_EXT_framebuffer_object || !GLEE_EXT_packed_depth_stencil)
	{
		Error("[hpb] EXT_framebuffer_object / EXT_packed_depth_stencil missing\n");
		return false;
	}
	if (!m_fbo) { glGenFramebuffersEXT(1, &m_fbo); glGenRenderbuffersEXT(1, &m_fbo_color); glGenRenderbuffersEXT(1, &m_fbo_depth); }
	glBindRenderbufferEXT(GL_RENDERBUFFER_EXT, m_fbo_color);
	glRenderbufferStorageEXT(GL_RENDERBUFFER_EXT, GL_RGBA8, w, h);
	glBindRenderbufferEXT(GL_RENDERBUFFER_EXT, m_fbo_depth);
	glRenderbufferStorageEXT(GL_RENDERBUFFER_EXT, GL_DEPTH24_STENCIL8_EXT, w, h);	// stencil shadow volumes
	glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, m_fbo);
	glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_RENDERBUFFER_EXT, m_fbo_color);
	glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, m_fbo_depth);
	glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_STENCIL_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, m_fbo_depth);
	GLenum st = glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT);
	glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
	if (st != GL_FRAMEBUFFER_COMPLETE_EXT) { Error("[hpb] frame buffer incomplete: 0x%x\n", st); return false; }
	m_fbo_w = w; m_fbo_h = h;
	return true;
}

void CHpbBridge1::cmd_frame(int id, const hpb_json& j)
{
	if (!ensure_fbo()) { reply_error(id, "can't create the frame buffer"); return; }
	int w = cMath::Max((int)j.num("w", 640), 16), h = cMath::Max((int)j.num("h", 480), 16);
	m_camera->SetAspect((float)w / (float)h);
	m_frame.active = true;
	m_frame.id = id; m_frame.w = w; m_frame.h = h;
	m_frame.frames_left = cMath::Max((int)j.num("settle", 1), 1);
	m_frame.linear = j.num("linear", 0) != 0;
	m_frame.t_start = GetApplicationTime();
}

void CHpbBridge1::begin_frame()
{
	glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, m_fbo);
	glViewport(0, 0, m_fbo_w, m_fbo_h);
}

void CHpbBridge1::end_frame()
{
	++m_frame_no;
	if (--m_frame.frames_left <= 0)
	{
		grab_and_reply();
		m_frame.active = false;
	}
	glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
}

// the window-size render (aspect of the requested frame) resampled to the requested size: box filter when
// shrinking, bilinear when growing
void CHpbBridge1::grab_and_reply()
{
	const int W = m_fbo_w, H = m_fbo_h, w = m_frame.w, h = m_frame.h;
	m_full.resize((size_t)W * H * 4);
	glPixelStorei(GL_PACK_ALIGNMENT, 4);
	glReadBuffer(GL_COLOR_ATTACHMENT0_EXT);
	glReadPixels(0, 0, W, H, GL_RGBA, GL_FLOAT, &m_full[0]);

	float* dst = m_shm.begin((unsigned)w, (unsigned)h);
	if (!dst) { reply_error(m_frame.id, "shared memory: can't map the frame"); return; }
	const float sx = (float)W / w, sy = (float)H / h;
	for (int y = 0; y < h; ++y)
	{
		for (int x = 0; x < w; ++x)
		{
			float acc[3] = { 0, 0, 0 };
			if (sx >= 1.0f && sy >= 1.0f)
			{
				int x0 = (int)(x * sx), x1 = cMath::Max((int)((x + 1) * sx), x0 + 1);
				int y0 = (int)(y * sy), y1 = cMath::Max((int)((y + 1) * sy), y0 + 1);
				if (x1 > W) x1 = W;
				if (y1 > H) y1 = H;
				int n = 0;
				for (int yy = y0; yy < y1; ++yy)
					for (int xx = x0; xx < x1; ++xx, ++n)
					{
						const float* s = &m_full[((size_t)yy * W + xx) * 4];
						acc[0] += s[0]; acc[1] += s[1]; acc[2] += s[2];
					}
				acc[0] /= n; acc[1] /= n; acc[2] /= n;
			}
			else
			{
				float fx = cMath::Clamp((x + 0.5f) * sx - 0.5f, 0.0f, (float)(W - 1));
				float fy = cMath::Clamp((y + 0.5f) * sy - 0.5f, 0.0f, (float)(H - 1));
				int ix = (int)fx, iy = (int)fy;
				int jx = cMath::Min(ix + 1, W - 1), jy = cMath::Min(iy + 1, H - 1);
				float tx = fx - ix, ty = fy - iy;
				for (int k = 0; k < 3; ++k)
				{
					float a = m_full[((size_t)iy * W + ix) * 4 + k], b = m_full[((size_t)iy * W + jx) * 4 + k];
					float c = m_full[((size_t)jy * W + ix) * 4 + k], d = m_full[((size_t)jy * W + jx) * 4 + k];
					acc[k] = (a * (1 - tx) + b * tx) * (1 - ty) + (c * (1 - tx) + d * tx) * ty;
				}
			}
			float* o = dst + ((size_t)y * w + x) * 4;
			for (int k = 0; k < 3; ++k) o[k] = m_frame.linear ? srgb_to_linear(acc[k]) : acc[k];
			o[3] = 1.0f;
		}
	}
	float ms = (float)(GetApplicationTime() - m_frame.t_start);
	unsigned int buf = m_shm.end(ms);
	hpb_json_writer wr;
	wr.i("id", m_frame.id).b("ok", true).s("shm", m_shm.name()).i("buf", (int)buf)
	  .i("w", w).i("h", h).i("seq", (int)m_shm.seq()).n("ms", ms);
	reply(wr);
}

// ---------------------------------------------------------------------------------------------------

static void write_default_material(const std::string& dir)
{
	if (dir.empty()) return;
	FILE* f = fopen((dir + "/hpb_default.mat").c_str(), "wb");
	if (f)
	{
		fputs("<Material>\n  <Main Type=\"Diffuse\" PhysicsMaterial=\"Default\" UseAlpha=\"False\" DepthTest=\"True\" />\n"
			  "  <TextureUnits>\n    <Diffuse File=\"hpb_default.tga\" Mipmaps=\"true\" Type=\"2D\" Wrap=\"Repeat\" />\n"
			  "  </TextureUnits>\n</Material>\n", f);
		fclose(f);
	}
	f = fopen((dir + "/hpb_default.tga").c_str(), "wb");
	if (f)
	{
		unsigned char hdr[18] = { 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 2, 0, 32, 8 };
		fwrite(hdr, 1, 18, f);
		for (int i = 0; i < 4; ++i) { unsigned char px[4] = { 180, 180, 180, 255 }; fwrite(px, 1, 4, f); }
		fclose(f);
	}
}

// light textures of the host. A spot light of HPL1 needs a projected texture (without one the light unit samples
// nothing and the light comes out black), lights attenuate by a 1D falloff texture:
//   hpb_sun_spot.tga     - white square: the sun lights the whole frustum evenly
//   hpb_spot.tga         - a white disk with a soft edge: the default gobo of Blender spot lamps
//   hpb_flat_falloff.tga - white: no attenuation along the sun's long throw
static void write_tga_gray(const std::string& path, int w, int h, const std::vector<unsigned char>& v)
{
	FILE* f = fopen(path.c_str(), "wb");
	if (!f) return;
	unsigned char hdr[18] = { 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0,
							  (unsigned char)(w & 255), (unsigned char)(w >> 8), (unsigned char)(h & 255), (unsigned char)(h >> 8), 32, 8 };
	fwrite(hdr, 1, 18, f);
	for (size_t i = 0; i < v.size(); ++i) { unsigned char px[4] = { v[i], v[i], v[i], 255 }; fwrite(px, 1, 4, f); }
	fclose(f);
}

static void write_light_textures(const std::string& dir)
{
	if (dir.empty()) return;
	const int n = 128;
	std::vector<unsigned char> sq(n * n, 255), disk(n * n), flat(64, 255);
	for (int y = 0; y < n; ++y)
		for (int x = 0; x < n; ++x)
		{
			if (x == 0 || y == 0 || x == n - 1 || y == n - 1) sq[y * n + x] = 0;	// the border stays dark (clamp)
			float dx = (x + 0.5f) / n * 2 - 1, dy = (y + 0.5f) / n * 2 - 1;
			float r = sqrtf(dx * dx + dy * dy), t = (1.0f - r) / 0.25f;			// soft outer quarter
			t = t < 0 ? 0 : (t > 1 ? 1 : t);
			disk[y * n + x] = (unsigned char)(255.0f * t * t * (3 - 2 * t) + 0.5f);
		}
	write_tga_gray(dir + "/hpb_sun_spot.tga", n, n, sq);
	write_tga_gray(dir + "/hpb_spot.tga", n, n, disk);
	write_tga_gray(dir + "/hpb_flat_falloff.tga", 64, 1, flat);
}

static void hide_window()
{
#ifdef _WIN32
	SDL_SysWMinfo info;
	SDL_VERSION(&info.version);
	if (SDL_GetWMInfo(&info) > 0) ShowWindow(info.window, SW_HIDE);
#endif
}

int hplMain(const tString& asCommandLine)
{
	CHpbArgs1 args;
	args.parse(asCommandLine);
	SetLogFile(cString::To16Char(args.log_file));
	Log("blender-hpl host %s, command line: %s\n", HPB_EXHIBIT, asCommandLine.c_str());

	// as cInit::Init of Penumbra (PenumbraOverture/Init.cpp) with the highest options
	iMaterial::SetQuality((eMaterialQuality)args.material_quality);
	cSetupVarContainer vars;
	vars.AddInt("ScreenWidth", args.screen_w);
	vars.AddInt("ScreenHeight", args.screen_h);
	vars.AddInt("ScreenBpp", 32);
	vars.AddBool("Fullscreen", false);
	vars.AddInt("Multisampling", 0);
	vars.AddInt("LogicUpdateRate", 60);
	vars.AddBool("UseSoundHardware", false);
	vars.AddInt("MaxSoundChannels", 8);
	vars.AddString("DeviceName", "NULL");
	vars.AddString("WindowCaption", "blender-hpl hpl1");
	cGame* game = hplNew(cGame, (hplNew(cSDLGameSetup, ()), vars));
	game->GetGraphics()->GetLowLevel()->SetVsyncActive(false);
	if (!args.show_window) hide_window();

	game->GetResources()->LoadResourceDirsFile(args.resources_cfg);
	if (!args.data_dir.empty())
	{
		write_default_material(args.data_dir);
		write_light_textures(args.data_dir);
		game->GetResources()->AddResourceDir(args.data_dir);
	}
	game->GetResources()->GetMaterialManager()->SetTextureFilter(eTextureFilter_Trilinear);
	game->GetResources()->GetMaterialManager()->SetTextureAnisotropy(8.0f);
	cGraphics* gfx = game->GetGraphics();
	gfx->GetRenderer3D()->SetShowShadows(args.shadow_quality > 0 ? eRendererShowShadows_All : eRendererShowShadows_None);
	gfx->GetRendererPostEffects()->SetActive(true);
	gfx->GetRendererPostEffects()->SetBloomActive(true);
	gfx->GetRendererPostEffects()->SetBloomSpread(6);
	gfx->GetRendererPostEffects()->SetMotionBlurActive(false);

	CHpbBridge1* bridge = hplNew(CHpbBridge1, (game, args));

	cUpdater* up = game->GetUpdater();
	cScene* scene = game->GetScene();
	const float step = 1.0f / 60.0f;
	up->OnStart();
	Log("[hpb] running\n");
	unsigned long t_prev = GetApplicationTime();
	float pending_time = 0;
	while (!bridge->quit())
	{
		unsigned long t_now = GetApplicationTime();
		pending_time += (float)(t_now - t_prev) / 1000.0f;
		t_prev = t_now;
		for (int n = 0; pending_time >= step && n < 4; ++n) { up->Update(step); pending_time -= step; }
		if (pending_time > step) pending_time = 0;
		bridge->poll();
		if (!bridge->wants_render()) { SDL_Delay(2); continue; }
		scene->UpdateRenderList(step);
		up->OnDraw();
		bridge->begin_frame();
		scene->Render(up, step);
		bridge->end_frame();
		gfx->GetLowLevel()->SwapBuffers();
		gfx->GetRenderer3D()->FetchOcclusionQueries();
		up->OnPostBufferSwap();
	}
	up->OnExit();
	Log("[hpb] exit\n");
	hplDelete(bridge);
	hplDelete(game);
	return 0;
}
