// HPB frame shared memory (writer side). Double buffer, see doc/protocol.md.
// Windows: named file mapping Local\<prefix>_<n>. POSIX (Linux check build, tests): shm_open("/<prefix>_<n>"),
// i.e. /dev/shm/<prefix>_<n> - the add-on client opens it by the name from the `frame` reply.
#pragma once

#include <stdio.h>
#include <string.h>
#include "hpb_proto.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#endif

class hpb_frame_shm
{
#ifdef _WIN32
	HANDLE				m_map;
#else
	int					m_fd;
	size_t				m_total;
	char				m_posix_name[100];
#endif
	hpb_frame_header*	m_hdr;
	unsigned int		m_capacity;
	unsigned int		m_gen;
	unsigned int		m_seq;
	char				m_name[96];
	char				m_prefix[64];

	void close()
	{
#ifdef _WIN32
		if (m_hdr) { UnmapViewOfFile(m_hdr); m_hdr = 0; }
		if (m_map) { CloseHandle(m_map); m_map = 0; }
#else
		if (m_hdr) { munmap(m_hdr, m_total); m_hdr = 0; }
		if (m_fd >= 0) { ::close(m_fd); m_fd = -1; shm_unlink(m_posix_name); }
#endif
		m_capacity = 0;
	}
	bool open(unsigned int capacity)
	{
		close();
		unsigned long long total = sizeof(hpb_frame_header) + 2ull * capacity;
#ifdef _WIN32
		sprintf(m_name, "Local\\%s_%u", m_prefix, m_gen++);
		m_map = CreateFileMappingA(INVALID_HANDLE_VALUE, 0, PAGE_READWRITE, (DWORD)(total >> 32), (DWORD)(total & 0xffffffffu), m_name);
		if (!m_map) return false;
		m_hdr = (hpb_frame_header*)MapViewOfFile(m_map, FILE_MAP_ALL_ACCESS, 0, 0, 0);
		if (!m_hdr) { close(); return false; }
#else
		sprintf(m_name, "%s_%u", m_prefix, m_gen++);
		sprintf(m_posix_name, "/%s", m_name);
		shm_unlink(m_posix_name);
		m_fd = shm_open(m_posix_name, O_CREAT | O_RDWR, 0600);
		if (m_fd < 0) return false;
		if (ftruncate(m_fd, (off_t)total) != 0) { close(); return false; }
		m_total = (size_t)total;
		void* p = mmap(0, m_total, PROT_READ | PROT_WRITE, MAP_SHARED, m_fd, 0);
		if (p == MAP_FAILED) { close(); return false; }
		m_hdr = (hpb_frame_header*)p;
#endif
		memset(m_hdr, 0, sizeof(*m_hdr));
		m_hdr->magic = HPB_FRAME_MAGIC;
		m_hdr->version = HPB_PROTO_VERSION;
		m_hdr->header_size = sizeof(hpb_frame_header);
		m_hdr->capacity = capacity;
		m_hdr->format = HPB_FRAME_FORMAT_RGBA32F;
		m_capacity = capacity;
		return true;
	}

public:
	hpb_frame_shm() :
#ifdef _WIN32
		m_map(0),
#else
		m_fd(-1), m_total(0),
#endif
		m_hdr(0), m_capacity(0), m_gen(0), m_seq(0)
	{
		m_name[0] = 0; strcpy(m_prefix, "hpb");
#ifndef _WIN32
		m_posix_name[0] = 0;
#endif
	}
	~hpb_frame_shm() { close(); }

	void set_prefix(const char* p) { strncpy(m_prefix, p, sizeof(m_prefix) - 1); m_prefix[sizeof(m_prefix) - 1] = 0; }

	// returns pointer to back buffer of w*h*4 floats, or 0
	float* begin(unsigned int w, unsigned int h)
	{
		unsigned int need = w * h * 16;
		if (need > m_capacity)
		{
			unsigned int cap = need + need / 4;	// headroom for small resizes
			if (!open(cap)) return 0;
		}
		unsigned int back = 1 - m_hdr->front;
		m_hdr->w[back] = w; m_hdr->h[back] = h;
		return (float*)((char*)m_hdr + m_hdr->header_size + back * m_capacity);
	}
	// publish back buffer; returns its index
	unsigned int end(float ms)
	{
		unsigned int back = 1 - m_hdr->front;
		m_hdr->seq[back] = ++m_seq;
		m_hdr->ms[back] = ms;
#ifdef _WIN32
		InterlockedExchange((volatile LONG*)&m_hdr->front, (LONG)back);
#else
		__sync_lock_test_and_set(&m_hdr->front, back);
#endif
		return back;
	}
	const char*		name() const	{ return m_name; }
	unsigned int	seq() const		{ return m_seq; }
};
