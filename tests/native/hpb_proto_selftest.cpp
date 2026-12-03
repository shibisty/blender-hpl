// The C++ side of the HPB protocol without an engine: hosts/common (server, JSON, frame shared memory) serving
// the add-on's Python client (tests/native/test_proto_native.py builds and runs it). Portable: GCC or MSVC.
//   hpb_proto_selftest <port>
#include "hpb_server.h"
#include "hpb_frame_shm.h"
#include "hpb_json.h"
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#define sleep_ms(x) Sleep(x)
#else
#include <unistd.h>
#define sleep_ms(x) usleep((x) * 1000)
#endif

int main(int argc, char** argv)
{
	unsigned short port = (unsigned short)(argc > 1 ? atoi(argv[1]) : 47099);
	hpb_server srv;
	hpb_frame_shm shm;
	char prefix[64]; sprintf(prefix, "hpb_selftest_%u", (unsigned)port);
	shm.set_prefix(prefix);
	if (!srv.start(port)) { fprintf(stderr, "can't listen\n"); return 1; }
	printf("ready %u\n", (unsigned)port); fflush(stdout);
	bool quit = false;
	while (!quit)
	{
		hpb_server::message* m = srv.pop();
		if (!m) { sleep_ms(1); continue; }
		hpb_json j;
		hpb_json_writer w;
		if (!j.parse(m->json)) { hpb_server::free_message(m); continue; }
		int id = j.has("id") ? (int)j.num("id") : -1;
		const char* cmd = j.str("cmd");
		w.i("id", id).b("ok", true);
		if (!strcmp(cmd, "hello"))
		{
			w.s("engine", "selftest").i("proto", HPB_PROTO_VERSION).s("level", "");
			w.begin_arr("levels").item("maps/a \"quoted\".map").item("maps/b.map").end_arr();
		}
		else if (!strcmp(cmd, "object.put"))
		{
			// echo what arrived: payload size and its byte sum (the payload follows the line in the same stream)
			unsigned int sum = 0;
			for (unsigned int i = 0; i < m->data_size; ++i) sum += m->data[i];
			float xf[16]; int n = j.arr("xform", xf, 16);
			w.i("size", (int)m->data_size).i("sum", (int)sum).i("xform_n", n).n("x12", n == 16 ? xf[3] : 0);
		}
		else if (!strcmp(cmd, "frame"))
		{
			int fw = (int)j.num("w", 8), fh = (int)j.num("h", 8);
			float* px = shm.begin(fw, fh);
			for (int y = 0; y < fh; ++y)
				for (int x = 0; x < fw; ++x)
				{
					float* p = px + (y * fw + x) * 4;
					p[0] = (float)x / fw; p[1] = (float)y / fh; p[2] = 0.25f; p[3] = 1.0f;
				}
			unsigned int buf = shm.end(1.5f);
			w.s("shm", shm.name()).i("buf", (int)buf).i("w", fw).i("h", fh).i("seq", (int)shm.seq());
		}
		else if (!strcmp(cmd, "quit")) quit = true;
		if (id >= 0) srv.send_line(w.line());
		hpb_server::free_message(m);
	}
	sleep_ms(50);
	return 0;
}
