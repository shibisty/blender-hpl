// Stand-in for the FBX SDK 2012 header (the SDK is no longer available). Only the names used in the
// declaration of cMeshLoaderFBX (impl/MeshLoaderFBX.h); the loader itself is compat/hpb_fbx_stub.cpp.
#pragma once
#define FBXSDK_NAMESPACE hpb_fbxsdk_stub
namespace hpb_fbxsdk_stub
{
	class KFbxScene; class KFbxImporter; class KFbxSdkManager; class KFbxDocument;
	class KFbxNode;
	class KFbxNodeAttribute { public: enum EAttributeType { eUNIDENTIFIED }; };
	class KFbxSkeleton { public: enum ESkeletonType { eROOT }; };
	class KFbxLink { public: enum ELinkMode { eNORMALIZE }; };
	enum ERotationOrder { eEULER_XYZ };
}
