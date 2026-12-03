// HPB TCP server: one client at a time, background receive thread, messages queued for the engine thread.
// The XRB server of blender-xray made portable: winsock2 + Win32 threads, or BSD sockets + pthreads.
// C++98, header-only.
#pragma once

#include <string.h>
#include <stdlib.h>

#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#pragma comment(lib, "ws2_32.lib")
typedef SOCKET				hpb_socket;
#define HPB_BAD_SOCKET		INVALID_SOCKET
#define hpb_closesocket		closesocket
#else
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <pthread.h>
typedef int					hpb_socket;
#define HPB_BAD_SOCKET		(-1)
#define hpb_closesocket		::close
#endif

class hpb_mutex
{
#ifdef _WIN32
	CRITICAL_SECTION m;
public:
	hpb_mutex()		{ InitializeCriticalSection(&m); }
	~hpb_mutex()	{ DeleteCriticalSection(&m); }
	void lock()		{ EnterCriticalSection(&m); }
	void unlock()	{ LeaveCriticalSection(&m); }
#else
	pthread_mutex_t m;
public:
	hpb_mutex()		{ pthread_mutex_init(&m, 0); }
	~hpb_mutex()	{ pthread_mutex_destroy(&m); }
	void lock()		{ pthread_mutex_lock(&m); }
	void unlock()	{ pthread_mutex_unlock(&m); }
#endif
};

class hpb_server
{
public:
	struct message
	{
		char*			json;		// zero-terminated line without '\n'
		unsigned char*	data;		// payload ("bytes":N), or 0
		unsigned int	data_size;
		message*		next;
	};

private:
	hpb_socket			m_listen;
	hpb_socket			m_client;
#ifdef _WIN32
	HANDLE				m_thread;
#else
	pthread_t			m_thread;
	bool				m_has_thread;
#endif
	hpb_mutex			m_cs_in;
	hpb_mutex			m_cs_out;
	message*			m_head;
	message*			m_tail;
	volatile long		m_stop;
	volatile long		m_connected;
	unsigned short		m_port;

	static unsigned int parse_bytes(const char* json)
	{
		const char* p = strstr(json, "\"bytes\"");
		if (!p) return 0;
		p = strchr(p, ':'); if (!p) return 0;
		return (unsigned int)strtoul(p + 1, 0, 10);
	}
	bool recv_all(char* dst, unsigned int n)
	{
		while (n)
		{
			int r = (int)recv(m_client, dst, (int)(n > 65536 ? 65536 : n), 0);
			if (r <= 0) return false;
			dst += r; n -= (unsigned int)r;
		}
		return true;
	}
	void push(message* m)
	{
		m_cs_in.lock();
		m->next = 0;
		if (m_tail) m_tail->next = m; else m_head = m;
		m_tail = m;
		m_cs_in.unlock();
	}
	void serve_client()
	{
		// buffered line reader; the line buffer grows as needed
		unsigned int cap = 4096, len = 0;
		char* line = (char*)malloc(cap);
		char buf[8192]; int have = 0, pos = 0;
		for (;;)
		{
			if (pos == have)
			{
				have = (int)recv(m_client, buf, sizeof(buf), 0);
				pos = 0;
				if (have <= 0) break;
			}
			char c = buf[pos++];
			if (c == '\r') continue;
			if (c != '\n')
			{
				if (len + 2 > cap) { cap *= 2; line = (char*)realloc(line, cap); }
				line[len++] = c;
				continue;
			}
			line[len] = 0;
			if (!len) continue;
			message* m = (message*)malloc(sizeof(message));
			m->json = (char*)malloc(len + 1); memcpy(m->json, line, len + 1);
			m->data = 0; m->data_size = parse_bytes(m->json);
			len = 0;
			if (m->data_size)
			{
				m->data = (unsigned char*)malloc(m->data_size);
				// payload: first what is left in the buffer, then straight from the socket
				unsigned int got = 0;
				int left = have - pos;
				if (left > 0)
				{
					got = (unsigned int)left < m->data_size ? (unsigned int)left : m->data_size;
					memcpy(m->data, buf + pos, got);
					pos += (int)got;
				}
				if (got < m->data_size && !recv_all((char*)m->data + got, m->data_size - got)) { free_message(m); break; }
			}
			push(m);
		}
		free(line);
	}
#ifdef _WIN32
	static DWORD WINAPI thread_proc(LPVOID self) { ((hpb_server*)self)->run(); return 0; }
#else
	static void* thread_proc(void* self) { ((hpb_server*)self)->run(); return 0; }
#endif
	void run()
	{
		while (!m_stop)
		{
			hpb_socket s = ::accept(m_listen, 0, 0);
			if (s == HPB_BAD_SOCKET) break;
			int one = 1; setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof(one));
			m_cs_out.lock(); m_client = s; m_cs_out.unlock();
			m_connected = 1;
			serve_client();
			m_connected = 0;
			m_cs_out.lock(); hpb_closesocket(m_client); m_client = HPB_BAD_SOCKET; m_cs_out.unlock();
		}
	}

public:
	hpb_server() : m_listen(HPB_BAD_SOCKET), m_client(HPB_BAD_SOCKET),
#ifdef _WIN32
		m_thread(0),
#else
		m_has_thread(false),
#endif
		m_head(0), m_tail(0), m_stop(0), m_connected(0), m_port(0)
	{
	}
	~hpb_server()
	{
		stop();
		message* m; while ((m = pop()) != 0) free_message(m);
	}

	bool start(unsigned short port)
	{
#ifdef _WIN32
		WSADATA wsa; if (WSAStartup(MAKEWORD(2, 2), &wsa)) return false;
#endif
		m_listen = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (m_listen == HPB_BAD_SOCKET) return false;
#ifndef _WIN32
		int one = 1; setsockopt(m_listen, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#endif
		sockaddr_in a; memset(&a, 0, sizeof(a));
		a.sin_family = AF_INET; a.sin_port = htons(port); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		if (::bind(m_listen, (sockaddr*)&a, sizeof(a)) || ::listen(m_listen, 1)) { hpb_closesocket(m_listen); m_listen = HPB_BAD_SOCKET; return false; }
		m_port = port;
#ifdef _WIN32
		m_thread = CreateThread(0, 0, thread_proc, this, 0, 0);
		return m_thread != 0;
#else
		m_has_thread = pthread_create(&m_thread, 0, thread_proc, this) == 0;
		return m_has_thread;
#endif
	}
	void stop()
	{
		m_stop = 1;
		if (m_listen != HPB_BAD_SOCKET)
		{
#ifndef _WIN32
			shutdown(m_listen, SHUT_RDWR);
#endif
			hpb_closesocket(m_listen); m_listen = HPB_BAD_SOCKET;
		}
		m_cs_out.lock();
#ifdef _WIN32
		if (m_client != HPB_BAD_SOCKET) shutdown(m_client, SD_BOTH);
#else
		if (m_client != HPB_BAD_SOCKET) shutdown(m_client, SHUT_RDWR);
#endif
		m_cs_out.unlock();
#ifdef _WIN32
		if (m_thread) { WaitForSingleObject(m_thread, 2000); CloseHandle(m_thread); m_thread = 0; }
		WSACleanup();
#else
		if (m_has_thread) { pthread_join(m_thread, 0); m_has_thread = false; }
#endif
	}
	unsigned short	port() const		{ return m_port; }
	bool			connected() const	{ return m_connected != 0; }

	// engine thread: take next message (caller frees with free_message)
	message* pop()
	{
		m_cs_in.lock();
		message* m = m_head;
		if (m) { m_head = m->next; if (!m_head) m_tail = 0; }
		m_cs_in.unlock();
		return m;
	}
	static void free_message(message* m) { if (!m) return; free(m->json); if (m->data) free(m->data); free(m); }

	// any thread: send one line (must end with '\n')
	void send_line(const char* line)
	{
		m_cs_out.lock();
		if (m_client != HPB_BAD_SOCKET)
		{
			int n = (int)strlen(line), off = 0;
			while (off < n) { int r = (int)::send(m_client, line + off, n - off, 0); if (r <= 0) break; off += r; }
		}
		m_cs_out.unlock();
	}
};
