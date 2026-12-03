// hplBridge for HPL2: Blender scene -> HPL2 world, frames of the original deferred renderer -> shared memory.
// Protocol: doc/protocol.md. The engine is not modified; the host only uses its public classes, the way the game
// (amnesia/src/game) and the editors (HPL2/tools/editors) do.
#pragma once

#include "hpl.h"
#include <map>
#include <string>
#include <vector>

#include "hpb_server.h"
#include "hpb_frame_shm.h"
#include "hpb_json.h"

struct CHpbArgs
{
	unsigned short	port;
	int				screen_w, screen_h;		// window = largest frame (G-buffers are made at this size)
	bool			show_window;
	std::string		data_dir;				// scene files from the add-on: .mat + .tga (a resource dir)
	std::string		resources_cfg;			// the game's resources.cfg (cwd = game folder)
	std::string		log_file;
	int				shadow_quality, shadow_res, parallax_quality, ssao_samples;
	int				sun_shadow_size;	// size of the "High" shadow map (the sun), 1024 = the engine's own
	bool			ssao, edge_smooth, parallax, refraction, world_reflection;

	CHpbArgs();
	void parse(const std::string& cmdline);
};

class CHpbBridge
{
public:
	CHpbBridge(hpl::cEngine* engine, const CHpbArgs& args);
	~CHpbBridge();

	void	poll();					// engine thread: run queued commands
	bool	wants_render() const;	// a frame is pending (otherwise the loop sleeps)
	void	after_render();			// engine thread, after cScene::Render: count frames, grab, reply
	bool	quit() const { return m_quit; }

private:
	struct Object
	{
		hpl::cMeshEntity*	entity;
		hpl::cMatrixf		xform;
	};
	struct Light
	{
		hpl::iLight*	light;
		std::string		type;
	};
	struct FrameReq
	{
		bool	active;
		int		id;
		int		w, h;
		int		frames_left;
		bool	linear;
		unsigned long t_start;
	};

	hpl::cEngine*			m_engine;
	CHpbArgs				m_args;
	hpb_server				m_srv;
	hpb_frame_shm			m_shm;
	bool					m_quit;

	hpl::cWorld*			m_world;
	bool					m_world_is_map;		// m_world came from LoadWorld (a game map)
	std::string				m_level;			// current map ("" = empty stand-in world)
	hpl::cCamera*			m_camera;
	hpl::cViewport*			m_viewport;
	hpl::cPostEffectComposite* m_post;
	hpl::iPostEffect*		m_bloom;

	hpl::iFrameBuffer*		m_fb;
	hpl::iTexture*			m_fb_tex;
	hpl::iDepthStencilBuffer* m_fb_depth;
	int						m_fb_w, m_fb_h;

	std::map<unsigned int, Object>	m_objects;
	std::map<unsigned int, Light>	m_lights;
	hpl::cLightSpot*		m_sun;
	float					m_sun_dir[3], m_sun_color[3];
	bool					m_sun_on;
	hpl::cLightBox*			m_ambient;
	float					m_bg[3];
	float					m_cam_far;
	bool					m_sun_shadow;	// Blender: Sun > Shadow
	bool					m_cam_set;
	float					m_cam_f[3], m_cam_r[3], m_cam_u[3];	// view direction and axes of the camera
	bool					m_vis_valid;			// m_vis_mn/mx: box of what the last frame showed (G-buffer depth)
	float					m_vis_mn[3], m_vis_mx[3];
	std::vector<unsigned char>	m_depth_buf;		// far plane asked by Blender
	float					m_sun_c[3], m_sun_r;	// bounding sphere the sun covers		// background colour: a sky box of that colour (see update_background)
	unsigned int			m_name_seq;
	unsigned int			m_frame_no;

	FrameReq				m_frame;
	std::vector<float>		m_pixels;

	// commands
	void	dispatch(hpb_server::message* m);
	void	reply(hpb_json_writer& w)						{ m_srv.send_line(w.line()); }
	void	reply_ok(int id);
	void	reply_error(int id, const char* text);

	void	cmd_hello(int id);
	void	cmd_status(int id);
	void	cmd_stage(int id, const char* level);
	void	cmd_camera(const hpb_json& j);
	void	cmd_env(int id, const hpb_json& j);
	void	cmd_frame(int id, const hpb_json& j);
	void	cmd_object_put(int id, const hpb_json& j, const unsigned char* data, unsigned int size);
	void	cmd_object_xform(int id, const hpb_json& j);
	void	cmd_object_remove(int id, unsigned int oid);
	void	cmd_light_put(int id, const hpb_json& j);
	void	cmd_light_remove(int id, unsigned int lid);
	void	cmd_sun(int id, const hpb_json& j);

	// world
	void	create_view();
	void	set_world(hpl::cWorld* world, bool is_map, const std::string& level);
	void	clear_scene();
	void	remove_object(unsigned int oid);
	void	remove_light(unsigned int lid);
	void	update_sun();
	void	update_background();
	void	fit_far();
	void	measure_visible();
	bool	scene_bounds(hpl::cVector3f& mn, hpl::cVector3f& mx);
	hpl::cMesh* build_mesh(const unsigned char* data, unsigned int size, std::string& err);
	std::string	unique_name(const char* prefix);
	void	list_maps(std::vector<std::string>& out);

	// frames
	bool	ensure_target(int w, int h);
	void	destroy_target();
	void	grab_and_reply();
};

hpl::cMatrixf hpb_matrix(const float* m);		// 16 floats, rows of cMatrixf (doc/protocol.md)
