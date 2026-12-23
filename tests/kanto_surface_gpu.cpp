// Build with cl /EHsc /std:c++20 /I<loader build>/runtime/game-mw13/ported
// tests/kanto_surface_gpu.cpp d3d9.lib user32.lib. No game files are needed.
#include <windows.h>
#include <d3d9.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "BayviewColor.generated.h"
#include "KantoStock.generated.h"
#include "KantoStockVisibility.generated.h"
#include "KantoSurface.generated.h"
#include "KantoSurfaceVisibility.generated.h"
using Microsoft::WRL::ComPtr;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"Failed line %d: %s\n",__LINE__,#x); return 1; } } while(0)
static void checkHR(HRESULT hr) {
    if (FAILED(hr)) { std::fprintf(stderr,"D3D9 error %#lx\n",hr); std::exit(2); }
}

int main() {
    HWND wnd=CreateWindowW(L"STATIC",L"ZL materials test",WS_POPUP,0,0,32,32,nullptr,nullptr,nullptr,nullptr);
    CHECK(wnd);
    ComPtr<IDirect3D9> api;
    api.Attach(Direct3DCreate9(D3D_SDK_VERSION));
    CHECK(api);
    D3DADAPTER_IDENTIFIER9 adapter{};
    checkHR(api->GetAdapterIdentifier(0,0,&adapter));
    std::printf("Device: %s\n",adapter.Description);
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed=TRUE; pp.hDeviceWindow=wnd; pp.SwapEffect=D3DSWAPEFFECT_DISCARD;
    pp.BackBufferWidth=pp.BackBufferHeight=32;
    ComPtr<IDirect3DDevice9> dev;
    checkHR(api->CreateDevice(0,D3DDEVTYPE_HAL,wnd,D3DCREATE_HARDWARE_VERTEXPROCESSING,&pp,&dev));
    ComPtr<IDirect3DSurface9> target,cpu;
    checkHR(dev->CreateRenderTarget(32,32,D3DFMT_A8R8G8B8,D3DMULTISAMPLE_NONE,0,FALSE,&target,nullptr));
    checkHR(dev->CreateOffscreenPlainSurface(32,32,D3DFMT_A8R8G8B8,D3DPOOL_SYSTEMMEM,&cpu,nullptr));
    checkHR(dev->SetRenderTarget(0,target.Get()));
    checkHR(dev->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE));
    checkHR(dev->SetRenderState(D3DRS_ZENABLE,FALSE));
    const D3DVERTEXELEMENT9 elems[]={
        {0,0,D3DDECLTYPE_FLOAT3,0,D3DDECLUSAGE_POSITION,0},
        {0,12,D3DDECLTYPE_FLOAT3,0,D3DDECLUSAGE_NORMAL,0},
        {0,24,D3DDECLTYPE_D3DCOLOR,0,D3DDECLUSAGE_COLOR,0},
        {0,28,D3DDECLTYPE_FLOAT2,0,D3DDECLUSAGE_TEXCOORD,0},
        {0,36,D3DDECLTYPE_FLOAT1,0,D3DDECLUSAGE_TEXCOORD,1},D3DDECL_END()
    };
    ComPtr<IDirect3DVertexDeclaration9> decl;
    ComPtr<IDirect3DVertexShader9> vs;
    checkHR(dev->CreateVertexDeclaration(elems,&decl));
    checkHR(dev->SetVertexDeclaration(decl.Get()));
    checkHR(dev->CreateVertexShader(reinterpret_cast<const DWORD*>(BayviewColorCode),&vs));
    checkHR(dev->SetVertexShader(vs.Get()));
    const float identity[]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    for (unsigned reg=5;reg<=13;reg+=4) checkHR(dev->SetVertexShaderConstantF(reg,identity,4));
    auto texture=[&](unsigned stage,DWORD rgba) {
        ComPtr<IDirect3DTexture9> t;
        checkHR(dev->CreateTexture(1,1,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&t,nullptr));
        D3DLOCKED_RECT r{};
        checkHR(t->LockRect(0,&r,nullptr,0));
        std::memcpy(r.pBits,&rgba,4);
        checkHR(t->UnlockRect(0));
        checkHR(dev->SetTexture(stage,t.Get()));
    };
    texture(0,0xff808080);
    texture(1,0xff603018);
    texture(7,0xcd008000);
    auto param=[&](unsigned reg,float x,float y=0,float z=0,float w=0){
        const float c[]={x,y,z,w};
        checkHR(dev->SetPixelShaderConstantF(reg,c,1));
    };
    param(0,.4f,.4f,.4f,1);param(1,.3f,.3f,.3f);param(2,-.42f,.49f,.76f);
    param(5,1000,.001f,0,1);param(6,0,0,3,1);param(7,1,1,1,1);
    param(81,0);param(84,0);param(86,0);param(95,0);param(96,1);param(97,107.f/255);
    auto sample=[&](const BYTE* code,float mode,bool bump,bool emit,float scale,DWORD ao=0xffffffff){
        ComPtr<IDirect3DPixelShader9> ps;
        checkHR(dev->CreatePixelShader(reinterpret_cast<const DWORD*>(code),&ps));
        checkHR(dev->SetPixelShader(ps.Get()));
        param(8,emit?1.f:0.f);param(98,bump?1.f:0.f,0,mode);
        const float uv[]={0,0,scale,1};
        checkHR(dev->SetVertexShaderConstantF(4,uv,1));
        struct Vertex {float x,y,z,nx,ny,nz; DWORD color; float u,v,exposure;};
        const Vertex q[]={{-1,-1,.5f,0,0,1,ao,0,0,1},{1,-1,.5f,0,0,1,ao,1,0,1},
                          {-1, 1,.5f,0,0,1,ao,0,1,1},{1, 1,.5f,0,0,1,ao,1,1,1}};
        checkHR(dev->Clear(0,nullptr,D3DCLEAR_TARGET,0xff030303,1,0));
        checkHR(dev->BeginScene());
        checkHR(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,q,sizeof(Vertex)));
        checkHR(dev->EndScene());
        checkHR(dev->GetRenderTargetData(target.Get(),cpu.Get()));
        D3DLOCKED_RECT r{}; DWORD result;
        checkHR(cpu->LockRect(&r,nullptr,D3DLOCK_READONLY));
        std::memcpy(&result,static_cast<BYTE*>(r.pBits)+r.Pitch*13+16*4,4);
        checkHR(cpu->UnlockRect());
        return int((result>>16)&255);
    };
    for (int hdr=0;hdr<2;++hdr) {
        const BYTE* code=hdr?KantoSurfaceCode:KantoStockCode;
        float day=hdr?0.f:1.f,night=hdr?0.f:2.f;
        int plain=sample(code,day,false,false,1);
        int shaded=sample(code,day,true,false,1);
        int mirrored=sample(code,day,true,false,-1);
        int degenerate=sample(code,day,true,false,0);
        int occluded=sample(code,day,false,false,1,0xff808080);
        int off=sample(code,night,false,false,1);
        int on=sample(code,night,false,true,1);
        int fade=sample(hdr?KantoSurfaceVisibilityCode:KantoStockVisibilityCode,day,false,false,1);
        std::printf("%s red: flat=%d bent=%d mirror=%d degenerate=%d AO=%d dark=%d lit=%d visibility=%d\n",
                    hdr?"SunSet":"stock",plain,shaded,mirrored,degenerate,occluded,off,on,fade);
        CHECK(plain>shaded && mirrored>shaded && degenerate==plain && occluded<plain);
        CHECK(off<on && fade==plain);
        texture(0,0x6a808080);
        CHECK(sample(code,day,false,false,1)==3);
        texture(0,0x6c808080);
        CHECK(sample(code,day,false,false,1)==plain);
        texture(0,0xff808080);
    }
    texture(0,0xffe0e0e0);
    param(99,0);
    int originalDay=sample(KantoStockCode,1,false,false,1);
    int originalNight=sample(KantoStockCode,2,false,false,1);
    param(99,1,1);
    int revisedDay=sample(KantoStockCode,1,false,false,1);
    int revisedNight=sample(KantoStockCode,2,false,false,1);
    std::printf("Bright stock surface red: day %d -> %d, night %d -> %d\n",originalDay,revisedDay,originalNight,revisedNight);
    CHECK(revisedDay<originalDay && revisedNight==originalNight);
    std::puts("PASS: 4 shaders, normal orientation, AO, emission, cutout and daytime highlight roll-off.");
}
