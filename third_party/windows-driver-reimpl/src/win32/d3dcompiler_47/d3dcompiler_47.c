/*
 * d3dcompiler_47.c - the whole export structure, read from the PE export directory.
 *
 * Every row is either a FORWARDER (the export RVA lands inside the export section, so it is a "DLL.Function" string) or
 * LOCAL CODE in this image. The harness re-verifies all of them: a forwarder must resolve to the address of the function
 * it names, and every local entry must resolve to code INSIDE this DLL's image.
 *
 * exports 29, forwarders 0
 */

typedef struct _D3DCOMPILER47_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} D3DCOMPILER47_EXPORT;

const char* const g_D3DCOMPILER47_ModuleName = "d3dcompiler_47.dll";

const D3DCOMPILER47_EXPORT g_D3DCOMPILER47_Exports[] = {
    { "D3DAssemble", 0 },
    { "D3DCompile", 0 },
    { "D3DCompile2", 0 },
    { "D3DCompileFromFile", 0 },
    { "D3DCompressShaders", 0 },
    { "D3DCreateBlob", 0 },
    { "D3DCreateFunctionLinkingGraph", 0 },
    { "D3DCreateLinker", 0 },
    { "D3DDecompressShaders", 0 },
    { "D3DDisassemble", 0 },
    { "D3DDisassemble10Effect", 0 },
    { "D3DDisassemble11Trace", 0 },
    { "D3DDisassembleRegion", 0 },
    { "D3DGetBlobPart", 0 },
    { "D3DGetDebugInfo", 0 },
    { "D3DGetInputAndOutputSignatureBlob", 0 },
    { "D3DGetInputSignatureBlob", 0 },
    { "D3DGetOutputSignatureBlob", 0 },
    { "D3DGetTraceInstructionOffsets", 0 },
    { "D3DLoadModule", 0 },
    { "D3DPreprocess", 0 },
    { "D3DReadFileToBlob", 0 },
    { "D3DReflect", 0 },
    { "D3DReflectLibrary", 0 },
    { "D3DReturnFailure1", 0 },
    { "D3DSetBlobPart", 0 },
    { "D3DStripShader", 0 },
    { "D3DWriteBlobToFile", 0 },
    { "DebugSetMute", 0 },
};

const int g_D3DCOMPILER47_ExportCount = (int)(sizeof(g_D3DCOMPILER47_Exports) / sizeof(g_D3DCOMPILER47_Exports[0]));