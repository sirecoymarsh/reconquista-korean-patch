// In-game Korean subtitles. The VM's existing fast-forward guard still decides whether a clip plays.
// The caption is a non-activating, click-through owned surface within the game's content viewport.
namespace rkvoice {
struct RKLine { int tag,beginMs,endMs,page,width,height; };
#include "caption-data.inc"
static constexpr uint32_t base=0x524b5600u;
static constexpr UINT signal=WM_APP+561;
static HWND pane=nullptr,owner=nullptr;
static int current=0,shown=0;
static ULONGLONG startMs=0;
static POINT prevLoc={};static SIZE prevDim={};
static const wchar_t klass[]=L"RKVoiceLine";
static bool known(uint32_t h){return h>base&&h<=base+7;}
static void note(const char*what,int id,int page,int ms,int x=0,int y=0,int width=0,int height=0){
 if(logFile&&perf){fprintf(logFile,"subtitle_%s id=%d page=%d ms=%d x=%d y=%d w=%d h=%d\n",what,id,page,ms,x,y,width,height);LogFlush();}
}
static void clear(){
 if(pane&&IsWindow(pane)){KillTimer(pane,1);if(IsWindowVisible(pane))ShowWindow(pane,SW_HIDE);}
 if(current)note("hide",current,shown,int(GetTickCount64()-startMs));
 current=shown=0;
}
static HRESULT raster(const RKLine& line,UINT width,UINT height,void* pixels){
 if(!wic||!width||!height||width>8192||height>4096)return E_INVALIDARG;
 using Microsoft::WRL::ComPtr;
 wchar_t path[MAX_PATH];if(swprintf_s(path,L"%s\\ko-cards\\voice-%02d.png",root,line.page)<=0)return E_INVALIDARG;
 ComPtr<IWICBitmapDecoder> dec;ComPtr<IWICBitmapFrameDecode> fr;
 ComPtr<IWICBitmapScaler> sc;ComPtr<IWICFormatConverter> conv;
 HRESULT hr=wic->CreateDecoderFromFilename(path,nullptr,GENERIC_READ,WICDecodeMetadataCacheOnLoad,dec.GetAddressOf());
 if(SUCCEEDED(hr))hr=dec->GetFrame(0,fr.GetAddressOf());
 UINT iw=0,ih=0;
 if(SUCCEEDED(hr))hr=fr->GetSize(&iw,&ih);
 if(SUCCEEDED(hr)&&(int(iw)!=line.width||int(ih)!=line.height))hr=E_INVALIDARG;
 if(SUCCEEDED(hr))hr=wic->CreateFormatConverter(conv.GetAddressOf());
 if(SUCCEEDED(hr))hr=conv->Initialize(fr.Get(),GUID_WICPixelFormat32bppPBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom);
 if(SUCCEEDED(hr))hr=wic->CreateBitmapScaler(sc.GetAddressOf());
 if(SUCCEEDED(hr))hr=sc->Initialize(conv.Get(),width,height,WICBitmapInterpolationModeFant);
 if(SUCCEEDED(hr))hr=sc->CopyPixels(nullptr,width*4,width*height*4,(BYTE*)pixels);
 return hr;
}
static bool draw(const RKLine&line,POINT pos,SIZE dim){
 HDC dc=CreateCompatibleDC(nullptr);if(!dc)return false;
 BITMAPINFO bi={};bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);bi.bmiHeader.biWidth=dim.cx;bi.bmiHeader.biHeight=-dim.cy;
 bi.bmiHeader.biPlanes=1;bi.bmiHeader.biBitCount=32;bi.bmiHeader.biCompression=BI_RGB;
 void* data=nullptr;HBITMAP bmp=CreateDIBSection(dc,&bi,DIB_RGB_COLORS,&data,nullptr,0);
 bool ok=false;
 if(bmp&&data){
  HRESULT hr=raster(line,UINT(dim.cx),UINT(dim.cy),data);
  if(SUCCEEDED(hr)){
   HGDIOBJ old=SelectObject(dc,bmp);POINT origin={0,0};BLENDFUNCTION blend={AC_SRC_OVER,0,255,AC_SRC_ALPHA};
   ok=UpdateLayeredWindow(pane,nullptr,&pos,&dim,dc,&origin,0,&blend,ULW_ALPHA)!=FALSE;
   SelectObject(dc,old);
  }else if(logFile&&perf){fprintf(logFile,"subtitle_decode_error page=%d hr=%08lx\n",line.page,hr);LogFlush();}
 }
 if(bmp)DeleteObject(bmp);DeleteDC(dc);return ok;
}
static void tick(){
 if(!current||!pane)return;
 if(!IsWindow(owner)||flowFast.value!=0||flowWarmStage==2){clear();return;}
 int t=int(GetTickCount64()-startMs);
 const RKLine* line=nullptr;
 for(auto&v:rkText)if(v.tag==current&&t>=v.beginMs&&t<v.endMs){line=&v;break;}
 if(!line){clear();return;}
 if(!IsWindowVisible(owner)||IsIconic(owner)){if(shown)ShowWindow(pane,SW_HIDE);shown=0;return;}
 const View v=Viewport(owner);
 if(v.w<100||v.h<75)return;
 SIZE dim{MulDiv(line->width,v.w,3200),MulDiv(line->height,v.h,2400)};
 POINT pt{v.x+(v.w-dim.cx)/2,v.y+MulDiv(v.h,553,600)-dim.cy};
 if(!ClientToScreen(owner,&pt))return;
 bool redraw=shown!=line->page||dim.cx!=prevDim.cx||dim.cy!=prevDim.cy;
 if(!redraw&&pt.x==prevLoc.x&&pt.y==prevLoc.y&&IsWindowVisible(pane))return;
 if(redraw&&!draw(*line,pt,dim)){note("error",current,line->page,t);clear();return;}
 HWND order=(GetWindowLongPtrW(owner,GWL_EXSTYLE)&WS_EX_TOPMOST)?HWND_TOPMOST:HWND_TOP;
 SetWindowPos(pane,order,pt.x,pt.y,dim.cx,dim.cy,SWP_NOACTIVATE|SWP_SHOWWINDOW|SWP_NOOWNERZORDER);
 if(redraw)note("show",current,line->page,int(GetTickCount64()-startMs),pt.x,pt.y,dim.cx,dim.cy);
 shown=line->page;prevLoc=pt;prevDim=dim;
}
static LRESULT CALLBACK paintProc(HWND h,UINT m,WPARAM w,LPARAM l){
 if(m==WM_NCHITTEST)return HTTRANSPARENT;
 if(m==WM_MOUSEACTIVATE)return MA_NOACTIVATE;
 if(m==WM_ERASEBKGND)return 1;
 if(m==WM_TIMER&&w==1){tick();return 0;}
 if(m==WM_NCDESTROY&&pane==h){current=shown=0;pane=nullptr;owner=nullptr;}
 return DefWindowProcW(h,m,w,l);
}
static bool prepare(HWND h){
 if(pane&&owner==h&&IsWindow(pane))return true;
 WNDCLASSEXW cls{};cls.cbSize=sizeof(cls);cls.lpfnWndProc=paintProc;cls.hInstance=GetModuleHandleW(nullptr);cls.lpszClassName=klass;
 if(!RegisterClassExW(&cls)&&GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)return false;
 pane=CreateWindowExW(WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,klass,L"",WS_POPUP,0,0,1,1,h,nullptr,cls.hInstance,nullptr);
 owner=h;return pane!=nullptr;
}
static void start(HWND h,int tag,DWORD created){
 ULONGLONG now=GetTickCount64();
 if(current==tag&&now-startMs<75)return;
 if(tag==7||tag<=0||tag>6||flowFast.value||flowWarmStage==2){clear();return;}
 DWORD age=DWORD(now)-created;
 if(age>=1500u){clear();return;}
 if(!prepare(h)){note("window_error",tag,0,int(age));return;}
 if(current)clear();current=tag;startMs=now-age;shown=0;
 note("start",tag,0,int(age));if(!SetTimer(pane,1,18,nullptr)){clear();return;}tick();
}
static void dispatch(uint32_t hash){
 if(flowFast.value||flowWarmStage==2){
  if(current&&owner)PostMessageW(owner,signal,7,LPARAM(GetTickCount()));return;
 }
 HWND h=Game();if(!h)return;
 const int tag=int(hash-base);
 if(GetWindowThreadProcessId(h,nullptr)==GetCurrentThreadId())start(h,tag,GetTickCount());
 else PostMessageW(h,signal,WPARAM(tag),LPARAM(GetTickCount()));
}
static bool handle(HWND h,UINT m,WPARAM w,LPARAM l){
 if(m==signal){start(h,int(w),DWORD(l));return true;}
 if(current){
  if(m==WM_CLOSE||m==WM_DESTROY||m==WM_COMMAND||m==WM_APP+87||m==WM_LBUTTONDOWN||m==WM_RBUTTONDOWN||
     (m==WM_KEYDOWN&&(w==VK_CONTROL||w==VK_SPACE||w==VK_ESCAPE||w==VK_RETURN||w==VK_F11)))clear();
  else if(m==WM_MOVE||m==WM_SIZE||m==WM_WINDOWPOSCHANGED)tick();
 }
 return false;
}
}
