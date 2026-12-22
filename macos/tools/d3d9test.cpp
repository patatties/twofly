// d3d9test.exe: a small Win32 Direct3D 9 program for the macOS tests (macos/README.md). It opens a window, says which
// Direct3D 9 it got (Wine's own wined3d, or DXVK), checks that the picture is right, and times two loads:
//   clear   Clear + Present
//   draws   the same with many small textured draw calls from a dynamic vertex buffer through a vertex and a pixel
//           shader, the way games of that time draw
//   d3d9test.exe [--frames n] [--draws n] [--width n] [--height n] [--log file] [--seconds n] [--hidden 1]
// As a dummy game in the smoke test (no arguments): TWOFLY_D3D9TEST_LOG=<file> is --log, and TWOFLY_D3D9TEST_CHILD=1
// starts the program once more and lets that one do the work, as a prelauncher starts a game.
// Vsync is off. --hidden 1 does not show the window. --seconds ends a load early on a slow machine. Exit code: 0 all fine, 1 something failed.
#include <windows.h>
#include <d3d9.h>
#include <d3dcompiler.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

static FILE* g_log;

static void Say(const char* fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    printf("%s\n", line);
    fflush(stdout);
    if (g_log) {
        fprintf(g_log, "%s\n", line);
        fflush(g_log);
    }
}

static int Fail(const char* what, HRESULT hr) {
    Say("D3D9TEST: FAILED %s hr=0x%08lx", what, (unsigned long)hr);
    return 1;
}

static double Now() {
    LARGE_INTEGER f, t;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / (double)f.QuadPart;
}

static void Pump() {
    MSG m;
    while (PeekMessageA(&m, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&m);
        DispatchMessageA(&m);
    }
}

struct Vertex {
    float x, y, z;
    DWORD color;
    float u, v;
};

static const char kVs[] =
    "float4 offset : register(c0);\n"
    "struct V { float3 p : POSITION; float4 c : COLOR0; float2 t : TEXCOORD0; };\n"
    "struct O { float4 p : POSITION; float4 c : COLOR0; float2 t : TEXCOORD0; };\n"
    "O main(V i) { O o; o.p = float4(i.p.xy + offset.xy, i.p.z, 1); o.c = i.c; o.t = i.t; return o; }\n";
static const char kPs[] =
    "sampler s : register(s0);\n"
    "float4 main(float4 c : COLOR0, float2 t : TEXCOORD0) : COLOR { return tex2D(s, t) * c; }\n";

static ID3DBlob* Compile(const char* src, const char* target) {
    static pD3DCompile compile = (pD3DCompile)(void*)GetProcAddress(LoadLibraryA("d3dcompiler_47.dll"), "D3DCompile");
    ID3DBlob *code = nullptr, *errors = nullptr;
    HRESULT hr = compile ? compile(src, strlen(src), nullptr, nullptr, nullptr, "main", target, 0, 0, &code, &errors)
                         : E_NOTIMPL;
    if (FAILED(hr)) Say("shader %s: hr=0x%08lx %s", target, (unsigned long)hr, errors ? (char*)errors->GetBufferPointer() : "");
    return SUCCEEDED(hr) ? code : nullptr;
}

// The colour of one pixel of the back buffer (0x00RRGGBB), read back from the GPU.
static bool Pixel(IDirect3DDevice9* dev, int x, int y, DWORD* rgb) {
    IDirect3DSurface9 *bb = nullptr, *sys = nullptr;
    D3DSURFACE_DESC d;
    bool ok = false;
    if (SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) && SUCCEEDED(bb->GetDesc(&d)) &&
        SUCCEEDED(dev->CreateOffscreenPlainSurface(d.Width, d.Height, d.Format, D3DPOOL_SYSTEMMEM, &sys, nullptr)) &&
        SUCCEEDED(dev->GetRenderTargetData(bb, sys))) {
        D3DLOCKED_RECT r;
        if (SUCCEEDED(sys->LockRect(&r, nullptr, D3DLOCK_READONLY))) {
            *rgb = *(DWORD*)((char*)r.pBits + y * r.Pitch + x * 4) & 0xffffff;
            sys->UnlockRect();
            ok = true;
        }
    }
    if (sys) sys->Release();
    if (bb) bb->Release();
    return ok;
}

static bool Near(DWORD a, DWORD b) {
    for (int s = 0; s < 24; s += 8)
        if (abs((int)((a >> s) & 255) - (int)((b >> s) & 255)) > 3) return false;
    return true;
}

int main(int argc, char** argv) {
    bool hidden = false;
    int frames = 300, draws = 1000, width = 640, height = 480, seconds = 30;
    for (int i = 1; i + 1 < argc; i += 2) {
        if (!strcmp(argv[i], "--frames")) frames = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--draws")) draws = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--width")) width = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--height")) height = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--seconds")) seconds = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--log")) g_log = fopen(argv[i + 1], "w");
        else if (!strcmp(argv[i], "--hidden")) hidden = atoi(argv[i + 1]) != 0;
    }
    char env[1024];
    if (!g_log && GetEnvironmentVariableA("TWOFLY_D3D9TEST_LOG", env, sizeof env)) g_log = fopen(env, "a");
    if (GetEnvironmentVariableA("TWOFLY_D3D9TEST_CHILD", env, sizeof env)) {
        SetEnvironmentVariableA("TWOFLY_D3D9TEST_CHILD", nullptr);
        STARTUPINFOA si = {};
        si.cb = sizeof si;
        PROCESS_INFORMATION pi = {};
        char self[MAX_PATH];
        GetModuleFileNameA(nullptr, self, MAX_PATH);
        Say("d3d9test: prelauncher, starting %s", self);
        if (g_log) fclose(g_log), g_log = nullptr;
        if (!CreateProcessA(self, nullptr, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return 1;
        WaitForSingleObject(pi.hProcess, INFINITE);
        DWORD code = 1;
        GetExitCodeProcess(pi.hProcess, &code);
        return (int)code;
    }
    Say("d3d9test: %d-bit, frames=%d draws=%d size=%dx%d", (int)sizeof(void*) * 8, frames, draws, width, height);
    // Not VK_ICD_FILENAMES: Wine passes VK_* on to its own Vulkan code but hides them from Windows programs.
    for (const char* n : {"WINEDLLOVERRIDES", "DXVK_STATE_CACHE_PATH"})
        Say("env %s=%s", n, GetEnvironmentVariableA(n, env, sizeof env) ? env : "");

    WNDCLASSA wc = {};
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "d3d9test";
    RegisterClassA(&wc);
    RECT rc = {0, 0, width, height};
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
    HWND wnd = CreateWindowExA(WS_EX_NOACTIVATE, wc.lpszClassName, "d3d9test", WS_OVERLAPPEDWINDOW, 20, 20,
                               rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, wc.hInstance, nullptr);
    if (!wnd) return Fail("CreateWindow", (HRESULT)GetLastError());
    if (!hidden) ShowWindow(wnd, SW_SHOWNOACTIVATE);
    Pump();

    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    char module[MAX_PATH] = "";
    GetModuleFileNameA(GetModuleHandleA("d3d9.dll"), module, MAX_PATH);
    Say("d3d9.dll: %s", module);
    if (!d3d) return Fail("Direct3DCreate9", E_FAIL);
    Say("adapters: %u", d3d->GetAdapterCount());
    D3DADAPTER_IDENTIFIER9 id = {};
    HRESULT hr = d3d->GetAdapterIdentifier(D3DADAPTER_DEFAULT, 0, &id);
    if (FAILED(hr)) return Fail("GetAdapterIdentifier", hr);
    Say("adapter: Description=\"%s\" Driver=\"%s\" VendorId=0x%04lx DeviceId=0x%04lx DriverVersion=%u.%u.%u.%u",
        id.Description, id.Driver, (unsigned long)id.VendorId, (unsigned long)id.DeviceId,
        HIWORD(id.DriverVersion.HighPart), LOWORD(id.DriverVersion.HighPart), HIWORD(id.DriverVersion.LowPart),
        LOWORD(id.DriverVersion.LowPart));

    D3DPRESENT_PARAMETERS pp = {};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferCount = 1;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferWidth = width;
    pp.BackBufferHeight = height;
    pp.hDeviceWindow = wnd;
    pp.EnableAutoDepthStencil = TRUE;
    pp.AutoDepthStencilFormat = D3DFMT_D24S8;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    IDirect3DDevice9* dev = nullptr;
    hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev);
    if (FAILED(hr)) return Fail("CreateDevice", hr);

    // --- Clear + Present ---
    double t0 = Now();
    int n = 0;
    for (; n < frames && Now() - t0 < seconds; ++n) {
        Pump();
        dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, D3DCOLOR_XRGB(n & 255, 64, 128), 1.0f, 0);
        hr = dev->Present(nullptr, nullptr, nullptr, nullptr);
        if (FAILED(hr)) return Fail("Present", hr);
    }
    DWORD px = 0;
    dev->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_XRGB(10, 20, 30), 1.0f, 0);
    if (!Pixel(dev, width / 2, height / 2, &px)) return Fail("read back the back buffer", E_FAIL);
    double secs = Now() - t0;
    if (!Near(px, 0x0a141e)) {
        Say("clear: pixel 0x%06lx, expected 0x0a141e", (unsigned long)px);
        return Fail("clear colour", E_FAIL);
    }
    Say("D3D9TEST: OK load=clear adapter=\"%s\" driver=\"%s\" frames=%d seconds=%.3f fps=%.1f", id.Description, id.Driver,
        n, secs, n / secs);

    // --- Many draw calls ---
    ID3DBlob *vsc = Compile(kVs, "vs_2_0"), *psc = Compile(kPs, "ps_2_0");
    IDirect3DVertexShader9* vs = nullptr;
    IDirect3DPixelShader9* ps = nullptr;
    if (!vsc || !psc) return Fail("compile the shaders", E_FAIL);
    if (FAILED(hr = dev->CreateVertexShader((const DWORD*)vsc->GetBufferPointer(), &vs))) return Fail("CreateVertexShader", hr);
    if (FAILED(hr = dev->CreatePixelShader((const DWORD*)psc->GetBufferPointer(), &ps))) return Fail("CreatePixelShader", hr);
    const D3DVERTEXELEMENT9 elements[] = {
        {0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
        {0, 12, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_COLOR, 0},
        {0, 16, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0},
        D3DDECL_END()};
    IDirect3DVertexDeclaration9* decl = nullptr;
    if (FAILED(hr = dev->CreateVertexDeclaration(elements, &decl))) return Fail("CreateVertexDeclaration", hr);
    // Two textures: plain white (A8R8G8B8) and DXT1 (white too), as games use.
    IDirect3DTexture9* tex[2] = {};
    D3DLOCKED_RECT lr;
    if (FAILED(hr = dev->CreateTexture(64, 64, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex[0], nullptr))) return Fail("CreateTexture A8R8G8B8", hr);
    tex[0]->LockRect(0, &lr, nullptr, 0);
    for (int y = 0; y < 64; ++y) memset((char*)lr.pBits + y * lr.Pitch, 0xff, 64 * 4);
    tex[0]->UnlockRect(0);
    if (FAILED(hr = dev->CreateTexture(64, 64, 1, 0, D3DFMT_DXT1, D3DPOOL_MANAGED, &tex[1], nullptr))) return Fail("CreateTexture DXT1", hr);
    tex[1]->LockRect(0, &lr, nullptr, 0);
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x) memcpy((char*)lr.pBits + y * lr.Pitch + x * 8, "\xff\xff\xff\xff\0\0\0\0", 8);
    tex[1]->UnlockRect(0);
    const UINT quad = 6 * sizeof(Vertex), vbSize = quad * 4096;
    IDirect3DVertexBuffer9* vb = nullptr;
    if (FAILED(hr = dev->CreateVertexBuffer(vbSize, D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &vb, nullptr)))
        return Fail("CreateVertexBuffer", hr);

    UINT at = 0;
    const DWORD green = D3DCOLOR_XRGB(32, 200, 64), blue = D3DCOLOR_XRGB(16, 32, 220);
    auto frame = [&](bool last) -> HRESULT {
        dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
        HRESULT r = dev->BeginScene();
        if (FAILED(r)) return r;
        dev->SetVertexShader(vs);
        dev->SetPixelShader(ps);
        dev->SetVertexDeclaration(decl);
        dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        dev->SetRenderState(D3DRS_ZENABLE, TRUE);
        dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
        dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        dev->SetStreamSource(0, vb, 0, sizeof(Vertex));
        const int side = 40;  // a grid of small quads; the last two are placed where the pixels are checked
        for (int i = 0; i < draws; ++i) {
            void* p = nullptr;
            const bool wrap = at + quad > vbSize;
            if (wrap) at = 0;
            if (FAILED(r = vb->Lock(at, quad, &p, at == 0 ? D3DLOCK_DISCARD : D3DLOCK_NOOVERWRITE))) return r;
            const float s = 0.02f, z = 0.9f;
            const DWORD c = (i & 1) ? blue : green;
            const Vertex q[6] = {{-s, -s, z, c, 0, 1}, {-s, s, z, c, 0, 0}, {s, s, z, c, 1, 0},
                                 {-s, -s, z, c, 0, 1}, {s, s, z, c, 1, 0},  {s, -s, z, c, 1, 1}};
            memcpy(p, q, sizeof q);
            vb->Unlock();
            float off[4] = {-0.95f + 1.9f * (i % side) / side, 0.95f - 1.9f * ((i / side) % side) / side, 0, 0};
            if (i == draws - 2) off[0] = -0.5f, off[1] = -0.97f;  // green, left
            if (i == draws - 1) off[0] = 0.5f, off[1] = -0.97f;   // blue, right
            dev->SetVertexShaderConstantF(0, off, 1);
            dev->SetTexture(0, tex[i & 1]);
            dev->SetRenderState(D3DRS_ALPHABLENDENABLE, (i & 4) ? TRUE : FALSE);
            if (FAILED(r = dev->DrawPrimitive(D3DPT_TRIANGLELIST, at / sizeof(Vertex), 2))) return r;
            at += quad;
        }
        r = dev->EndScene();
        return FAILED(r) || last ? r : dev->Present(nullptr, nullptr, nullptr, nullptr);
    };
    draws &= ~1;
    for (int i = 0; i < 20; ++i)  // shaders and pipelines are compiled now, not while timing
        if (FAILED(hr = frame(false))) return Fail("warm-up frame", hr);
    if (!Pixel(dev, 0, 0, &px)) return Fail("read back the back buffer", E_FAIL);
    t0 = Now();
    for (n = 0; n < frames && Now() - t0 < seconds; ++n) {
        Pump();
        if (FAILED(hr = frame(false))) return Fail("frame", hr);
    }
    if (FAILED(hr = frame(true))) return Fail("last frame", hr);
    DWORD left = 0, right = 0;
    const int y = (int)(height * 0.985);
    if (!Pixel(dev, width / 4, y, &left) || !Pixel(dev, width * 3 / 4, y, &right)) return Fail("read back the back buffer", E_FAIL);
    secs = Now() - t0;
    Say("draws: pixels left=0x%06lx (expected 0x20c840) right=0x%06lx (expected 0x1020dc)", (unsigned long)left, (unsigned long)right);
    if (!Near(left, 0x20c840) || !Near(right, 0x1020dc)) return Fail("picture of the draw calls", E_FAIL);
    dev->Present(nullptr, nullptr, nullptr, nullptr);
    Say("D3D9TEST: OK load=draws adapter=\"%s\" driver=\"%s\" draws=%d frames=%d seconds=%.3f fps=%.1f", id.Description,
        id.Driver, draws, n, secs, n / secs);

    // --- Fixed function, a cube texture, a render target and a Reset: what games also do ---
    IDirect3DTexture9* rt = nullptr;
    IDirect3DSurface9 *rts = nullptr, *bb = nullptr;
    dev->SetVertexShader(nullptr);
    dev->SetPixelShader(nullptr);
    if (FAILED(hr = dev->CreateTexture(128, 128, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &rt, nullptr))) return Fail("render target texture", hr);
    rt->GetSurfaceLevel(0, &rts);
    dev->GetRenderTarget(0, &bb);
    dev->SetDepthStencilSurface(nullptr);
    dev->SetRenderTarget(0, rts);
    dev->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_ARGB(255, 200, 100, 50), 1.0f, 0);
    dev->SetRenderTarget(0, bb);
    dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
    dev->BeginScene();
    struct { float x, y, z, w; DWORD c; float u, v; } tl[4] = {{0, 0, 0, 1, 0xffffffff, 0, 0}, {(float)width, 0, 0, 1, 0xffffffff, 1, 0},
        {0, (float)height, 0, 1, 0xffffffff, 0, 1}, {(float)width, (float)height, 0, 1, 0xffffffff, 1, 1}};
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
    dev->SetTexture(0, rt);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, TRUE);
    dev->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATER);
    dev->SetRenderState(D3DRS_ALPHAREF, 128);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, tl, sizeof tl[0]);
    dev->EndScene();
    if (!Pixel(dev, width / 2, height / 2, &px)) return Fail("read back the back buffer", E_FAIL);
    if (!Near(px, 0xc86432)) {
        Say("fixed function: pixel 0x%06lx, expected 0xc86432", (unsigned long)px);
        return Fail("fixed function picture", E_FAIL);
    }

    // --- Alpha test: DXVK compares against a push constant, so a pixel stage whose push constant range is
    // missing (the 1.10.3 size typo) reads an alpha reference of 0 and lets alpha 0.25 through. Both the fixed
    // function pixel stage and ps_2_0 (what Call of Duty 2 uses for foliage) must discard 0.25 and keep 1.0. ---
    dev->SetTexture(0, tex[0]);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    auto alphaTest = [&](IDirect3DPixelShader9* shader, DWORD argb, const char* what) -> bool {
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
        dev->BeginScene();
        tl[0].c = tl[1].c = tl[2].c = tl[3].c = argb;
        dev->SetPixelShader(shader);
        dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, tl, sizeof tl[0]);
        dev->EndScene();
        const DWORD want = ((argb >> 24) & 0xff) > 128 ? (argb & 0xffffff) : 0;
        DWORD got = 0;
        if (!Pixel(dev, width / 2, height / 2, &got) || !Near(got, want)) {
            Say("alpha test %s: pixel 0x%06lx, expected 0x%06lx", what, (unsigned long)got, (unsigned long)want);
            return false;
        }
        return true;
    };
    if (!alphaTest(nullptr, 0xffc86432, "fixed function keep")) return Fail("alpha test picture", E_FAIL);
    if (!alphaTest(nullptr, 0x40c86432, "fixed function discard")) return Fail("alpha test picture", E_FAIL);
    if (!alphaTest(ps, 0xffc86432, "ps_2_0 keep")) return Fail("alpha test picture", E_FAIL);
    if (!alphaTest(ps, 0x40c86432, "ps_2_0 discard")) return Fail("alpha test picture", E_FAIL);
    dev->SetPixelShader(nullptr);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_CURRENT);
    for (auto& v : tl) v.c = 0xffffffff;

    // --- Pixel shader 1.1 (its texture type is only known when drawing) with a plain and with a cube texture ---
    static const DWORD kPs11[] = {0xffff0101, 0x00000042, 0xb00f0000,                              // tex t0
                                  0x00000005, 0x800f0000, 0xb0e40000, 0x90e40000, 0x0000ffff};     // mul r0, t0, v0
    IDirect3DPixelShader9* ps11 = nullptr;
    IDirect3DCubeTexture9* cube = nullptr;
    if (FAILED(hr = dev->CreatePixelShader(kPs11, &ps11))) return Fail("CreatePixelShader ps_1_1", hr);
    if (FAILED(hr = dev->CreateCubeTexture(16, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &cube, nullptr))) return Fail("CreateCubeTexture", hr);
    for (int f = 0; f < 6; ++f) {
        if (FAILED(hr = cube->LockRect((D3DCUBEMAP_FACES)f, 0, &lr, nullptr, 0))) return Fail("lock the cube texture", hr);
        for (int row = 0; row < 16; ++row)
            for (int x = 0; x < 16; ++x) ((DWORD*)((char*)lr.pBits + row * lr.Pitch))[x] = 0xff40c080;
        cube->UnlockRect((D3DCUBEMAP_FACES)f, 0);
    }
    auto ps1 = [&](IDirect3DBaseTexture9* t, DWORD expected, const char* what) -> bool {
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
        dev->BeginScene();
        dev->SetTexture(0, t);
        dev->SetPixelShader(ps11);
        dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, tl, sizeof tl[0]);
        dev->SetPixelShader(nullptr);
        dev->EndScene();
        const bool ok = Pixel(dev, width / 2, height / 2, &px) && Near(px, expected);
        Say("%s: pixel 0x%06lx (expected 0x%06lx)", what, (unsigned long)px, (unsigned long)expected);
        return ok;
    };
    if (!ps1(rt, 0xc86432, "ps_1_1 plain texture")) return Fail("ps_1_1 picture", E_FAIL);
    if (!ps1(cube, 0x40c080, "ps_1_1 cube texture")) return Fail("ps_1_1 cube picture", E_FAIL);

    // --- A shadow map: a depth texture that is compared while sampling ---
    IDirect3DTexture9 *depth = nullptr, *dummy = nullptr;
    IDirect3DSurface9 *depths = nullptr, *dummys = nullptr;
    ID3DBlob* shc = Compile("sampler s : register(s0);\n"
                            "float4 main(float4 c : COLOR0) : COLOR { return tex2Dproj(s, float4(0.5, 0.5, c.r, 1)).rrrr; }\n", "ps_2_0");
    IDirect3DPixelShader9* shadow = nullptr;
    if (!shc || FAILED(hr = dev->CreatePixelShader((const DWORD*)shc->GetBufferPointer(), &shadow))) return Fail("shadow shader", hr);
    if (FAILED(hr = dev->CreateTexture(64, 64, 1, D3DUSAGE_DEPTHSTENCIL, D3DFMT_D24S8, D3DPOOL_DEFAULT, &depth, nullptr))) return Fail("depth texture D24S8", hr);
    if (FAILED(hr = dev->CreateTexture(64, 64, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &dummy, nullptr))) return Fail("render target texture", hr);
    depth->GetSurfaceLevel(0, &depths);
    dummy->GetSurfaceLevel(0, &dummys);
    dev->SetRenderTarget(0, dummys);
    dev->SetDepthStencilSurface(depths);
    dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 0.5f, 0);
    dev->SetDepthStencilSurface(nullptr);
    dev->SetRenderTarget(0, bb);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    DWORD lit = 1, dark = 1;
    for (int i = 0; i < 2; ++i) {
        for (auto& v : tl) v.c = i ? 0xffb2b2b2 : 0xff4d4d4d;  // depth 0.7 (behind 0.5) and 0.3 (in front)
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_XRGB(9, 9, 9), 1.0f, 0);
        dev->BeginScene();
        dev->SetTexture(0, depth);
        dev->SetPixelShader(shadow);
        dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, tl, sizeof tl[0]);
        dev->SetPixelShader(nullptr);
        dev->EndScene();
        if (!Pixel(dev, width / 2, height / 2, i ? &dark : &lit)) return Fail("read back the back buffer", E_FAIL);
    }
    Say("shadow map: in front 0x%06lx (expected 0xffffff), behind 0x%06lx (expected 0x000000)", (unsigned long)lit, (unsigned long)dark);
    if (!Near(lit, 0xffffff) || !Near(dark, 0)) return Fail("shadow map picture", E_FAIL);

    dev->SetTexture(0, nullptr);
    dev->SetStreamSource(0, nullptr, 0, 0);
    depths->Release(), depth->Release(), dummys->Release(), dummy->Release(), cube->Release();
    rts->Release(), rt->Release(), bb->Release(), vb->Release();
    pp.BackBufferWidth = 800;
    pp.BackBufferHeight = 600;
    if (FAILED(hr = dev->Reset(&pp))) return Fail("Reset to 800x600", hr);
    dev->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_XRGB(1, 2, 3), 1.0f, 0);
    if (FAILED(hr = dev->Present(nullptr, nullptr, nullptr, nullptr))) return Fail("Present after Reset", hr);
    Say("D3D9TEST: OK load=features (render target, fixed function, alpha test, ps_1_1, cube texture, shadow map, Reset)");
    Say("D3D9TEST: DONE");
    return 0;
}
