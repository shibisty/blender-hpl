// HPB protocol (blender-hpl): shared constants and the shared-memory frame layout (see doc/protocol.md).
// The same protocol as XRB of blender-xray (line JSON over TCP + double-buffered RGBA32F frame), its own magic.
// C++98, no dependencies: compiles with VS2003-era HPL1 code, the VS2010-era HPL2 trees and GCC.
#pragma once

#define HPB_PROTO_VERSION			0
#define HPB_FRAME_MAGIC				0x46425048u		// 'HPBF'
#define HPB_FRAME_FORMAT_RGBA32F	1u

#define HPB_MESH_MAGIC				0x4D425048u		// 'HPBM', object.put payload (doc/protocol.md)
#define HPB_MESH_VERSION			1u

#pragma pack(push, 4)
struct hpb_frame_header
{
	unsigned int	magic;
	unsigned int	version;
	unsigned int	header_size;
	unsigned int	capacity;		// bytes per buffer
	unsigned int	front;			// 0|1
	unsigned int	seq[2];
	unsigned int	w[2];
	unsigned int	h[2];
	unsigned int	format;
	float			ms[2];
	unsigned int	reserved[2];
};
#pragma pack(pop)

typedef char hpb_static_assert_header_size[(sizeof(hpb_frame_header) == 64) ? 1 : -1];
