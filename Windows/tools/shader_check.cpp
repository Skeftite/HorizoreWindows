// Compiles shaders/pov.hlsl exactly like the app does (vs_5_0 / ps_5_0) and prints the compiler's messages.
//   shader_check path\to\pov.hlsl
#include <windows.h>
#include <d3dcompiler.h>

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

static bool compile(const std::string& source, const char* entry, const char* target) {
    ID3DBlob* code = nullptr;
    ID3DBlob* messages = nullptr;
    const HRESULT hr = D3DCompile(source.data(), source.size(), "pov.hlsl", nullptr, nullptr, entry, target,
                                  D3DCOMPILE_OPTIMIZATION_LEVEL1, 0, &code, &messages);
    if (messages) std::fwrite(messages->GetBufferPointer(), 1, messages->GetBufferSize(), stderr);
    std::printf("%s (%s): %s\n", entry, target, SUCCEEDED(hr) ? "ok" : "FAILED");
    if (code) code->Release();
    if (messages) messages->Release();
    return SUCCEEDED(hr);
}

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: shader_check pov.hlsl\n");
        return 2;
    }
    std::ifstream in(argv[1], std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    if (!in) {
        std::fprintf(stderr, "cannot read %s\n", argv[1]);
        return 2;
    }
    const std::string source = text.str();
    const bool ok = compile(source, "povVertex", "vs_5_0") & compile(source, "povFragment", "ps_5_0");
    return ok ? 0 : 1;
}
