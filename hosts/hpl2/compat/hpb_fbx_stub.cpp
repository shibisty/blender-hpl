// cMeshLoaderFBX without the FBX SDK: supports no file types, loads nothing. Replaces MeshLoaderFBX.cpp
// (the games ship .dae and .msh models; .fbx was used only by the editors' import).
#include "impl/MeshLoaderFBX.h"

namespace hpl {

	cMeshLoaderFBX::cMeshLoaderFBX(iLowLevelGraphics *apLowLevelGraphics, cMeshLoaderMSH *apMeshLoaderMSH, bool abLoadAndSaveMSHFormat)
		: iMeshLoader(apLowLevelGraphics), mpSdkManager(0), mbLog(false), mbLowLog(false),
		  mbLoadAndSaveMSHFormat(abLoadAndSaveMSHFormat), mpMeshLoaderMSH(apMeshLoaderMSH)
	{
	}

	cMeshLoaderFBX::~cMeshLoaderFBX()
	{
	}

	cMesh* cMeshLoaderFBX::LoadMesh(const tWString& asFile, tMeshLoadFlag aFlags)
	{
		return 0;
	}

	cAnimation* cMeshLoaderFBX::LoadAnimation(const tWString& asFile)
	{
		return 0;
	}
}
