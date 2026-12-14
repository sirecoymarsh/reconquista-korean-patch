// 1.4 4단계 mfmovie (설계 8절): movie-hd\<원본 이름>.mp4 가 있을 때만 Media Foundation 으로 튼다. MP4 가 없으면 이 코드는 아무것도
// 하지 않는다(로그도 예전 그대로). RECON_OFF=mfmovie 거나 MF 를 못 쓰면(N 에디션·장치·열기·첫 디코드 실패) 예전 그대로 MCIWnd.
//
// 엔진(0x43ed40·0x43ee30·0x43ef50)은 MCIWndCreateA(파일 없이, 스타일 0x5000c60a) → MCIWNDM_OPENA(파일) → MoveWindow(800×600 좌표) →
// MCIWNDM_SETVOLUME → MCI_PLAY 로 틀고(0x43ee30 은 MCI_STOP·SETTIMEFORMAT "ms"·MCI_SEEK·MCIWNDM_PLAYTO, 0x43ef50 은 SETREPEAT 1 + WM_COMMAND
// MCI_PLAY), 「재생 중?」(0x43f050)은 MCIWNDM_GETMODEA 가 "playing" 인지 본다(대기 0x41b350 이 10 ms 마다, 넘길 수 있으면 입력 깃발도).
// 닫기는 DestroyWindow. MCIWndCreateA 는 파일을 받지 않으므로 부른 함수의 첫 인자(파일)를 스택에서 읽는다(돌아갈 곳이 그 세 자리일 때만).
// 새 길: MovieCreate 가 우리 창(가짜 MCIWnd, "ReconMovieWnd")을 돌려주고, 그 창의 프로시저가 위 메시지에 답한다(모르는 것은 로그).
// 재생은 전용 스레드(MTA)의 IMFMediaEngine 프레임 서버 → 전용 D3D11 장치·전용 스왑체인 → 그 창. 게임 표시 장치(gpu_engine.inc)는 안 건드린다.
// 소리는 MF 가 낸다(같은 프로세스의 오디오 세션). 첫 디코드(CANPLAY)까지 MovieCreate 안에서 기다리고, 안 되면 창을 닫고 MCI 로 간다.
// 시험(RECON_PERF): WM_APP+80 op 250 상태, 251 lp=k 다음 프레임 갈무리(qa\mf-shot-<k>.bmp), 252 프로세스 자원 수, 253 영상 창에 클릭.
// 기록(RECON_MOVIE_TRACE=1): 엔진이 영상 창에 보내는 메시지·돌려받은 값, 부모로 오는 MCIWnd 알림, 포커스(MCI·MF 둘 다 같은 줄).
#include <mfapi.h>
#include <mfmediaengine.h>
#include <d3d11_4.h>
#include <tlhelp32.h>
#pragma comment(lib,"mfuuid.lib")
#pragma comment(lib,"oleaut32.lib")

static bool MfOn(){static const bool on=!Off(OFF_MFMOVIE);return on;}
static bool MovieTrace(){static const bool on=GetEnvironmentVariableW(L"RECON_MOVIE_TRACE",nullptr,0)>0;return on;}
// 세 스레드(엔진·그리기·MF 알림)가 부른다: 한 줄을 버퍼에 다 만들어 한 번에 쓴다(나눠 쓰면 줄이 섞인다)
static void MfLog(const char*fmt,...){if(!logFile)return;char b[4096];va_list a;va_start(a,fmt);int n=vsnprintf(b,sizeof b-1,fmt,a);va_end(a);if(n<0)return;n=std::min(n,int(sizeof b)-2);b[n]='\n';b[n+1]=0;fputs(b,logFile);fflush(logFile);}
static struct MfApi{bool tried=false,ok=false;HMODULE dll=nullptr;
 HRESULT(WINAPI*Startup)(ULONG,DWORD)=nullptr;HRESULT(WINAPI*Shutdown)()=nullptr;
 HRESULT(WINAPI*CreateAttributes)(IMFAttributes**,UINT32)=nullptr;HRESULT(WINAPI*CreateDXGIDeviceManager)(UINT*,IMFDXGIDeviceManager**)=nullptr;} mfApi;
static bool MfLoad(){if(mfApi.tried)return mfApi.ok;mfApi.tried=true;
 mfApi.dll=LoadLibraryExW(L"mfplat.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
 if(mfApi.dll){mfApi.Startup=(decltype(mfApi.Startup))GetProcAddress(mfApi.dll,"MFStartup");mfApi.Shutdown=(decltype(mfApi.Shutdown))GetProcAddress(mfApi.dll,"MFShutdown");
  mfApi.CreateAttributes=(decltype(mfApi.CreateAttributes))GetProcAddress(mfApi.dll,"MFCreateAttributes");mfApi.CreateDXGIDeviceManager=(decltype(mfApi.CreateDXGIDeviceManager))GetProcAddress(mfApi.dll,"MFCreateDXGIDeviceManager");}
 mfApi.ok=mfApi.Startup&&mfApi.Shutdown&&mfApi.CreateAttributes&&mfApi.CreateDXGIDeviceManager;
 MfLog("mf_load ok=%d dll=%d",int(mfApi.ok),int(mfApi.dll!=nullptr));return mfApi.ok;}

enum{MF_MODE_STOP=0,MF_MODE_PLAY=1,MF_MODE_PAUSE=2};
struct MfPlayer final:IMFMediaEngineNotify{
 std::atomic<ULONG> refs{1};HWND wnd=nullptr;std::wstring path;std::string name;
 HANDLE th=nullptr,readyEv=nullptr,canplayEv=nullptr,errorEv=nullptr,quitEv=nullptr,wake=nullptr;std::atomic<bool> quit{false};
 std::mutex mu;   // 엔진 호출은 두 스레드(엔진 스레드의 창 프로시저, 그리기 스레드)에서 이것을 쥐고
 Microsoft::WRL::ComPtr<ID3D11Device> dev;Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx;Microsoft::WRL::ComPtr<IMFDXGIDeviceManager> mgr;UINT token=0;
 Microsoft::WRL::ComPtr<IMFMediaEngine> eng;Microsoft::WRL::ComPtr<IDXGISwapChain1> sc;
 std::atomic<int> state{0};HRESULT openHr=S_OK;const char*openWhy="";
 std::atomic<int> mode{MF_MODE_STOP};std::atomic<bool> ended{false},loop{false},haveFrame{false},redraw{false},sizeDirty{false};
 std::atomic<int> cw{1},chh{1},shotReq{-1};std::atomic<double> playTo{-1};std::atomic<int> errCode{0};std::atomic<long> errHr{0};
 DWORD vw=0,vh=0;double durMs=0;UINT scW=1,scH=1;int swapEffect=-1;
 uint64_t frames=0,transferFails=0,presentFails=0,occluded=0,backwards=0,repeats=0;LONGLONG lastPts=-1,firstPts=-1;ULONGLONG t0=GetTickCount64(),playTick=0;
 std::string timeFormat="(default)";
 // IUnknown / IMFMediaEngineNotify (알림은 MF 스레드에서: 잠금 없이 원자값·이벤트만)
 STDMETHODIMP QueryInterface(REFIID r,void**p) override{if(!p)return E_POINTER;if(r==__uuidof(IUnknown)||r==__uuidof(IMFMediaEngineNotify)){*p=static_cast<IMFMediaEngineNotify*>(this);AddRef();return S_OK;}*p=nullptr;return E_NOINTERFACE;}
 STDMETHODIMP_(ULONG) AddRef() override{return ++refs;}
 STDMETHODIMP_(ULONG) Release() override{ULONG n=--refs;if(!n)delete this;return n;}
 STDMETHODIMP EventNotify(DWORD ev,DWORD_PTR p1,DWORD p2) override{
  switch(ev){
  case MF_MEDIA_ENGINE_EVENT_CANPLAY:SetEvent(canplayEv);break;
  case MF_MEDIA_ENGINE_EVENT_ERROR:errCode=int(p1);errHr=long(p2);SetEvent(errorEv);if(state==1){mode=MF_MODE_STOP;MfLog("mf_error code=%d hr=%08lx at_ms=%llu",int(p1),(unsigned long)p2,GetTickCount64()-playTick);}break;
  case MF_MEDIA_ENGINE_EVENT_ENDED:ended=true;if(!loop){mode=MF_MODE_STOP;MfLog("mf_ended frames=%llu ms=%llu",(unsigned long long)frames,playTick?GetTickCount64()-playTick:0ull);}else repeats++;break;
  case MF_MEDIA_ENGINE_EVENT_WAITING:case MF_MEDIA_ENGINE_EVENT_STALLED:if(perf)MfLog("mf_event ev=%lu",ev);break;
  default:break;}
  return S_OK;}
 ~MfPlayer(){for(HANDLE h:{th,readyEv,canplayEv,errorEv,quitEv,wake})if(h)CloseHandle(h);}
 HRESULT Open();void Loop();void Draw(LONGLONG pts,bool fresh);void Shot(ID3D11Texture2D*bb,int k,LONGLONG pts,const RECT&dst);void Teardown();
 static DWORD WINAPI ThreadMain(void*self){auto*p=(MfPlayer*)self;
  HRESULT co=CoInitializeEx(nullptr,COINIT_MULTITHREADED);HRESULT up=mfApi.Startup(MF_VERSION,MFSTARTUP_FULL);
  HRESULT hr=SUCCEEDED(up)?p->Open():up;if(FAILED(up))p->openWhy="startup";
  if(FAILED(hr)){p->openHr=hr;p->state=-1;SetEvent(p->readyEv);}else{p->state=1;SetEvent(p->readyEv);p->Loop();}
  p->Teardown();if(SUCCEEDED(up))mfApi.Shutdown();if(SUCCEEDED(co))CoUninitialize();p->Release();return 0;}
};
static MfPlayer* mfCur=nullptr;
static uint64_t mfPlays=0;

HRESULT MfPlayer::Open(){using Microsoft::WRL::ComPtr;
 static const D3D_FEATURE_LEVEL fls[]={D3D_FEATURE_LEVEL_11_1,D3D_FEATURE_LEVEL_11_0,D3D_FEATURE_LEVEL_10_1,D3D_FEATURE_LEVEL_10_0};D3D_FEATURE_LEVEL got{};
 HRESULT hr=D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT|D3D11_CREATE_DEVICE_VIDEO_SUPPORT,fls,4,D3D11_SDK_VERSION,&dev,&got,&ctx);
 if(hr==E_INVALIDARG)hr=D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT|D3D11_CREATE_DEVICE_VIDEO_SUPPORT,fls+1,3,D3D11_SDK_VERSION,&dev,&got,&ctx);
 if(FAILED(hr)){openWhy="device";return hr;}
 {ComPtr<ID3D11Multithread> mt;if(FAILED(dev.As(&mt))){openWhy="multithread";return E_NOINTERFACE;}mt->SetMultithreadProtected(TRUE);}
 if(FAILED(hr=mfApi.CreateDXGIDeviceManager(&token,&mgr))||FAILED(hr=mgr->ResetDevice(dev.Get(),token))){openWhy="dxgi_manager";return hr;}
 ComPtr<IMFMediaEngineClassFactory> fac;if(FAILED(hr=CoCreateInstance(CLSID_MFMediaEngineClassFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&fac)))){openWhy="factory";return hr;}
 ComPtr<IMFAttributes> at;if(FAILED(hr=mfApi.CreateAttributes(&at,3))){openWhy="attributes";return hr;}
 at->SetUnknown(MF_MEDIA_ENGINE_DXGI_MANAGER,mgr.Get());at->SetUnknown(MF_MEDIA_ENGINE_CALLBACK,static_cast<IMFMediaEngineNotify*>(this));at->SetUINT32(MF_MEDIA_ENGINE_VIDEO_OUTPUT_FORMAT,DXGI_FORMAT_B8G8R8A8_UNORM);
 if(FAILED(hr=fac->CreateInstance(0,at.Get(),&eng))){openWhy="engine";return hr;}
 eng->SetAutoPlay(FALSE);eng->SetPreload(MF_MEDIA_ENGINE_PRELOAD_AUTOMATIC);
 BSTR b=SysAllocString(path.c_str());hr=eng->SetSource(b);SysFreeString(b);if(FAILED(hr)){openWhy="source";return hr;}
 HANDLE hs[3]={canplayEv,errorEv,quitEv};DWORD r=WaitForMultipleObjects(3,hs,FALSE,5000);
 if(r!=WAIT_OBJECT_0){openWhy=r==WAIT_OBJECT_0+1?"decode":r==WAIT_OBJECT_0+2?"quit":"timeout";return r==WAIT_OBJECT_0+1&&FAILED(errHr.load())?HRESULT(errHr.load()):E_FAIL;}
 {std::lock_guard<std::mutex> g(mu);eng->GetNativeVideoSize(&vw,&vh);durMs=eng->GetDuration()*1000.0;}
 if(!vw||!vh){openWhy="no_video";return E_FAIL;}
 ComPtr<IDXGIDevice> dd;ComPtr<IDXGIAdapter> ad;ComPtr<IDXGIFactory2> f2;
 if(FAILED(hr=dev.As(&dd))||FAILED(hr=dd->GetAdapter(&ad))||FAILED(hr=ad->GetParent(IID_PPV_ARGS(&f2)))){openWhy="dxgi_factory";return hr;}
 scW=UINT(std::max(1,cw.load()));scH=UINT(std::max(1,chh.load()));
 DXGI_SWAP_CHAIN_DESC1 d{};d.Width=scW;d.Height=scH;d.Format=DXGI_FORMAT_B8G8R8A8_UNORM;d.SampleDesc.Count=1;d.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;d.Scaling=DXGI_SCALING_STRETCH;d.AlphaMode=DXGI_ALPHA_MODE_IGNORE;
 const DXGI_SWAP_EFFECT effects[]={DXGI_SWAP_EFFECT_FLIP_DISCARD,DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL,DXGI_SWAP_EFFECT_DISCARD};
 for(int k=0;k<3&&!sc;k++){d.SwapEffect=effects[k];d.BufferCount=k<2?2:1;if(SUCCEEDED(hr=f2->CreateSwapChainForHwnd(dev.Get(),wnd,&d,nullptr,nullptr,&sc)))swapEffect=k;}
 if(!sc){openWhy="swapchain";return hr;}
 f2->MakeWindowAssociation(wnd,DXGI_MWA_NO_WINDOW_CHANGES|DXGI_MWA_NO_ALT_ENTER);
 return S_OK;}
void MfPlayer::Shot(ID3D11Texture2D*bb,int k,LONGLONG pts,const RECT&dst){
 D3D11_TEXTURE2D_DESC td{};bb->GetDesc(&td);td.Usage=D3D11_USAGE_STAGING;td.BindFlags=0;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;td.MiscFlags=0;
 Microsoft::WRL::ComPtr<ID3D11Texture2D> st;D3D11_MAPPED_SUBRESOURCE m{};bool ok=false;wchar_t p[MAX_PATH];swprintf_s(p,L"%s\\qa\\mf-shot-%02d.bmp",root,k);
 if(SUCCEEDED(dev->CreateTexture2D(&td,nullptr,&st))){ctx->CopyResource(st.Get(),bb);if(SUCCEEDED(ctx->Map(st.Get(),0,D3D11_MAP_READ,0,&m))){
  FILE*f=nullptr;if(!_wfopen_s(&f,p,L"wb")&&f){BITMAPFILEHEADER fh{};BITMAPINFOHEADER ih{};ih.biSize=sizeof ih;ih.biWidth=LONG(td.Width);ih.biHeight=-LONG(td.Height);ih.biPlanes=1;ih.biBitCount=32;ih.biSizeImage=td.Width*td.Height*4;
   fh.bfType=0x4d42;fh.bfOffBits=sizeof fh+sizeof ih;fh.bfSize=fh.bfOffBits+ih.biSizeImage;fwrite(&fh,sizeof fh,1,f);fwrite(&ih,sizeof ih,1,f);
   for(UINT y=0;y<td.Height;y++)fwrite((const char*)m.pData+size_t(y)*m.RowPitch,1,size_t(td.Width)*4,f);ok=!ferror(f);fclose(f);}
  ctx->Unmap(st.Get(),0);}}
 MfLog("mf_shot k=%d ok=%d pts_ms=%.1f size=%ux%u dst=%ld,%ld,%ld,%ld video=%lux%lu",k,int(ok),double(pts)/1e4,td.Width,td.Height,dst.left,dst.top,dst.right,dst.bottom,vw,vh);}
void MfPlayer::Draw(LONGLONG pts,bool fresh){using Microsoft::WRL::ComPtr;
 ComPtr<ID3D11Texture2D> bb;if(FAILED(sc->GetBuffer(0,IID_PPV_ARGS(&bb))))return;
 // 비율 지키기: 창 안에 영상의 화면비(GetVideoAspectRatio, 없으면 화소 크기)대로 가운데, 남는 곳은 검정
 DWORD ax=0,ay=0;{std::lock_guard<std::mutex> g(mu);if(FAILED(eng->GetVideoAspectRatio(&ax,&ay))||!ax||!ay){ax=vw;ay=vh;}}
 double sx=double(scW)/ax,sy=double(scH)/ay,s=std::min(sx,sy);LONG w=LONG(ax*s+.5),h=LONG(ay*s+.5);RECT dst{LONG(scW-w)/2,LONG(scH-h)/2,0,0};dst.right=dst.left+w;dst.bottom=dst.top+h;
 MFVideoNormalizedRect src{0.f,0.f,1.f,1.f};MFARGB border{0,0,0,255};HRESULT hr;
 {std::lock_guard<std::mutex> g(mu);hr=eng->TransferVideoFrame(bb.Get(),&src,&dst,&border);}
 if(FAILED(hr)){if(transferFails++<5)MfLog("mf_transfer_fail hr=%08lx",(unsigned long)hr);return;}
 int k=shotReq.exchange(-1);if(k>=0)Shot(bb.Get(),k,pts,dst);
 bb.Reset();hr=sc->Present(0,0);   // 영상 속도는 OnVideoStreamTick 이 정한다(숨은 데스크톱에서 수직 동기 기다림 없음)
 if(hr==DXGI_STATUS_OCCLUDED)occluded++;else if(FAILED(hr)&&presentFails++<5)MfLog("mf_present_fail hr=%08lx",(unsigned long)hr);
 haveFrame=true;if(!fresh)return;
 frames++;if(firstPts<0)firstPts=pts;if(lastPts>=0&&pts<lastPts&&!loop)backwards++;lastPts=pts;
 if(perf)MfLog("mf_frame n=%llu pts_ms=%.1f dst=%ld,%ld,%ld,%ld",(unsigned long long)frames,double(pts)/1e4,dst.left,dst.top,dst.right,dst.bottom);}
void MfPlayer::Loop(){
 HANDLE timer=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_ALL_ACCESS);if(!timer)timer=CreateWaitableTimerW(nullptr,FALSE,nullptr);
 while(!quit){
  if(sizeDirty.exchange(false)){UINT w=UINT(std::max(1,cw.load())),h=UINT(std::max(1,chh.load()));if(w!=scW||h!=scH){ctx->ClearState();ctx->Flush();HRESULT hr=sc->ResizeBuffers(0,w,h,DXGI_FORMAT_UNKNOWN,0);
   if(SUCCEEDED(hr)){scW=w;scH=h;}if(perf)MfLog("mf_resize w=%u h=%u hr=%08lx",w,h,(unsigned long)hr);}redraw=true;}
  LONGLONG pts=0;bool fresh=false;{std::lock_guard<std::mutex> g(mu);fresh=eng->OnVideoStreamTick(&pts)==S_OK;}
  if(fresh)Draw(pts,true);else if(redraw.exchange(false)&&haveFrame)Draw(lastPts,false);
  double to=playTo;if(to>=0&&mode==MF_MODE_PLAY){double t;{std::lock_guard<std::mutex> g(mu);t=eng->GetCurrentTime()*1000.0;}if(t>=to){{std::lock_guard<std::mutex> g(mu);eng->Pause();}playTo=-1;mode=MF_MODE_STOP;MfLog("mf_playto_reached at_ms=%.0f",t);}}
  LARGE_INTEGER due;due.QuadPart=-20000;if(timer)SetWaitableTimer(timer,&due,0,nullptr,nullptr,FALSE);HANDLE hs[2]={timer,wake};if(timer)WaitForMultipleObjects(2,hs,FALSE,50);else WaitForSingleObject(wake,2);}
 if(timer)CloseHandle(timer);}
void MfPlayer::Teardown(){if(eng){std::lock_guard<std::mutex> g(mu);eng->Shutdown();}
 sc.Reset();eng.Reset();if(ctx){ctx->ClearState();ctx->Flush();}ctx.Reset();if(mgr&&dev)mgr->ResetDevice(nullptr,token);mgr.Reset();dev.Reset();}

// 엔진 스레드의 기다림: 다른 스레드가 이 스레드의 창에 보내는 메시지(DXGI 등)는 받아 준다(교착 방지)
static bool MfWait(HANDLE h,DWORD ms){ULONGLONG end=GetTickCount64()+ms;for(;;){ULONGLONG now=GetTickCount64();DWORD left=now>=end?0:DWORD(end-now);
 DWORD r=MsgWaitForMultipleObjectsEx(1,&h,left,QS_SENDMESSAGE,0);if(r==WAIT_OBJECT_0)return true;if(r!=WAIT_OBJECT_0+1)return false;MSG m;PeekMessageW(&m,nullptr,0,0,PM_NOREMOVE|PM_QS_SENDMESSAGE);}}
static const char* MfModeName(int m){return m==MF_MODE_PLAY?"playing":m==MF_MODE_PAUSE?"paused":"stopped";}
static void MfCloseLog(MfPlayer*p,const char*why){
 MfLog("mf_close why=%s frames=%llu first_pts_ms=%.1f last_pts_ms=%.1f backwards=%llu repeats=%llu transfer_fail=%llu present_fail=%llu occluded=%llu err=%d ms=%llu",why,(unsigned long long)p->frames,p->firstPts<0?-1.0:double(p->firstPts)/1e4,p->lastPts<0?-1.0:double(p->lastPts)/1e4,
  (unsigned long long)p->backwards,(unsigned long long)p->repeats,(unsigned long long)p->transferFails,(unsigned long long)p->presentFails,(unsigned long long)p->occluded,p->errCode.load(),GetTickCount64()-p->t0);}
static LRESULT CALLBACK MfProc(HWND h,UINT m,WPARAM w,LPARAM l){
 auto*p=(MfPlayer*)GetWindowLongPtrW(h,GWLP_USERDATA);if(!p)return DefWindowProcW(h,m,w,l);
 auto known=[&](const char*what,LRESULT r){if(perf||MovieTrace())MfLog("mf_msg m=%x %s w=%x l=%lx ret=%lx",m,what,unsigned(w),(unsigned long)l,(unsigned long)r);return r;};
 auto play=[&](){std::lock_guard<std::mutex> g(p->mu);if(p->ended&&!p->loop)MfLog("mf_play_after_end");p->eng->Play();p->mode=MF_MODE_PLAY;p->ended=false;if(!p->playTick)p->playTick=GetTickCount64();SetEvent(p->wake);};
 switch(m){
 case 0x499:return known("open",0);   // MCIWNDM_OPENA: 이미 MovieCreate 에서 열었다
 case 0x46e:{std::lock_guard<std::mutex> g(p->mu);p->eng->SetVolume(std::clamp(double(l)/1000.0,0.0,1.0));}return known("setvolume",0);
 case 0x806:play();return known("play",0);   // MCI_PLAY
 case 0x808:{std::lock_guard<std::mutex> g(p->mu);p->eng->Pause();p->mode=MF_MODE_STOP;p->playTo=-1;}return known("stop",0);   // MCI_STOP
 case 0x807:{double pos=l==-1?0.0:l==-2?p->durMs:double(l);std::lock_guard<std::mutex> g(p->mu);p->eng->SetCurrentTime(pos/1000.0);p->ended=false;}return known("seek",0);   // MCI_SEEK (ms)
 case 0x477:p->timeFormat=l?(const char*)l:"";return known("settimeformat",0);   // MCIWNDM_SETTIMEFORMATA
 case 0x47b:p->playTo=double(l);play();return known("playto",0);   // MCIWNDM_PLAYTO
 case 0x472:{p->loop=l!=0;std::lock_guard<std::mutex> g(p->mu);p->eng->SetLoop(l!=0);}return known("setrepeat",0);   // MCIWNDM_SETREPEAT
 case WM_COMMAND:if(LOWORD(w)==0x806){play();return known("command_play",0);}break;
 case 0x46a:{int md=p->mode;const char*s=MfModeName(md);if(l&&w)strncpy_s((char*)l,size_t(w),s,_TRUNCATE);   // MCIWNDM_GETMODEA: 0x43f050 이 "playing" 과 견준다
  return md==MF_MODE_PLAY?526:md==MF_MODE_PAUSE?529:525;}   // MCI_MODE_PLAY·PAUSE·STOP
 case WM_SIZE:p->cw=LOWORD(l);p->chh=HIWORD(l);p->sizeDirty=true;SetEvent(p->wake);return 0;
 case WM_PAINT:{PAINTSTRUCT ps;BeginPaint(h,&ps);EndPaint(h,&ps);p->redraw=true;SetEvent(p->wake);return 0;}
 case WM_DESTROY:{p->quit=true;SetEvent(p->quitEv);SetEvent(p->wake);HANDLE th=p->th;
  if(th&&!MfWait(th,8000))MfLog("mf_join_timeout");
  MfCloseLog(p,"destroy");SetWindowLongPtrW(h,GWLP_USERDATA,0);if(mfCur==p)mfCur=nullptr;p->Release();return 0;}
 default:if(m>=WM_USER&&m<0x500){if(perf||MovieTrace())MfLog("mf_msg_unknown m=%x w=%x l=%lx",m,unsigned(w),(unsigned long)l);else{static std::unordered_set<UINT> seen;if(seen.insert(m).second)MfLog("mf_msg_unknown m=%x w=%x l=%lx",m,unsigned(w),(unsigned long)l);}return 0;}}
 return DefWindowProcW(h,m,w,l);}
static const wchar_t MF_CLASS[]=L"ReconMovieWnd";
static HINSTANCE MfSelf(){HMODULE m=nullptr;GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,(LPCWSTR)&MfProc,&m);return m;}
// MovieCreate 에서: file = 엔진 영상 함수의 첫 인자. movie-hd\<이름>.mp4 가 있고 MF 로 첫 디코드까지 되면 우리 창, 아니면 nullptr(→ MCI)
static HWND MfCreate(HWND parent,HINSTANCE inst,DWORD style,const char*file){
 if(!MfOn()||!file||!*file)return nullptr;
 const char*base=file;for(const char*q=file;*q;q++)if(*q=='\\'||*q=='/')base=q+1;std::string stem=base;size_t dot=stem.rfind('.');if(dot!=std::string::npos)stem.resize(dot);
 wchar_t ws[MAX_PATH]{};if(!MultiByteToWideChar(932,0,stem.c_str(),-1,ws,MAX_PATH))return nullptr;
 wchar_t mp4[MAX_PATH];swprintf_s(mp4,L"%s\\movie-hd\\%s.mp4",root,ws);DWORD a=GetFileAttributesW(mp4);if(a==INVALID_FILE_ATTRIBUTES||(a&FILE_ATTRIBUTE_DIRECTORY))return nullptr;   // MP4 없음: 예전 그대로
 LONGLONG c0=Now();
 if(!MfLoad()){MfLog("mf_fallback why=load");return nullptr;}
 static bool reg=false;if(!reg){WNDCLASSW wc{};wc.lpfnWndProc=MfProc;wc.hInstance=MfSelf();wc.lpszClassName=MF_CLASS;wc.hbrBackground=(HBRUSH)GetStockObject(BLACK_BRUSH);wc.hCursor=LoadCursor(nullptr,IDC_ARROW);reg=RegisterClassW(&wc)!=0||GetLastError()==ERROR_CLASS_ALREADY_EXISTS;}
 if(!reg){MfLog("mf_fallback why=class err=%lu",GetLastError());return nullptr;}
 auto*p=new MfPlayer();p->path=mp4;p->name=stem;
 for(HANDLE*e:{&p->readyEv,&p->canplayEv,&p->errorEv,&p->quitEv})*e=CreateEventW(nullptr,TRUE,FALSE,nullptr);p->wake=CreateEventW(nullptr,FALSE,FALSE,nullptr);
 HWND w=CreateWindowExW(0,MF_CLASS,L"",style&0xffff0000u,0,0,0,0,parent,nullptr,MfSelf(),nullptr);(void)inst;
 if(!w){MfLog("mf_fallback why=window err=%lu",GetLastError());p->Release();return nullptr;}
 p->wnd=w;SetWindowLongPtrW(w,GWLP_USERDATA,(LONG_PTR)p);
 p->AddRef();p->th=CreateThread(nullptr,0,MfPlayer::ThreadMain,p,0,nullptr);if(!p->th){p->Release();DestroyWindow(w);MfLog("mf_fallback why=thread");return nullptr;}
 bool ready=MfWait(p->readyEv,7000);
 if(!ready||p->state!=1){const char*why=!ready?"wait":p->openWhy;HRESULT hr=p->openHr;MfLog("mf_fallback why=%s hr=%08lx err=%d ms=%.1f",why,(unsigned long)hr,p->errCode.load(),Ms(c0));DestroyWindow(w);return nullptr;}
 mfCur=p;mfPlays++;
 MfLog("mf_open name=%s video=%lux%lu dur_ms=%.0f swap=%d play=%llu ms=%.1f",stem.c_str(),p->vw,p->vh,p->durMs,p->swapEffect,(unsigned long long)mfPlays,Ms(c0));
 return w;}
// 영상 함수(0x43ed40·0x43ee30·0x43ef50)가 0x454cc0(jmp [MCIWndCreateA])를 부른 자리에서, 그 함수의 첫 인자(파일)는 돌아갈 주소 칸 + 0x1c
static const char* MovieFileArg(void**ra){__try{uintptr_t r=uintptr_t(*ra);if(r!=0x43eda5&&r!=0x43ee8b&&r!=0x43efb2)return nullptr;const char*f=*(const char**)((char*)ra+0x1c);if(!f)return nullptr;volatile char c=f[0];(void)c;return f;}
 __except(EXCEPTION_EXECUTE_HANDLER){return nullptr;}}
// 기록(RECON_MOVIE_TRACE): 엔진이 영상 창에 보내는 SendMessageA(IAT 0x474234)와 DestroyWindow(0x47426c)
static int movieTraceLastMode=-2;static uint64_t movieTraceModePolls=0;
static LRESULT WINAPI MovieTraceSend(HWND h,UINT m,WPARAM w,LPARAM l){LRESULT r=SendMessageA(h,m,w,l);
 if(h&&h==movieWnd){if(m==0x46a){char s[64]{};if(l&&w)strncpy_s(s,(const char*)l,_TRUNCATE);int md=!strcmp(s,"playing")?1:!strcmp(s,"stopped")?0:!strcmp(s,"paused")?2:3;movieTraceModePolls++;
   if(md!=movieTraceLastMode){MfLog("movie_msg m=46a getmode=%s ret=%ld polls=%llu",s,long(r),(unsigned long long)movieTraceModePolls);movieTraceLastMode=md;}}
  else if(m==0x499||m==0x477){const char*s=l?(const char*)l:"";const char*b=s;for(const char*q=s;*q;q++)if(*q=='\\'||*q=='/')b=q+1;MfLog("movie_msg m=%x w=%x l=\"%s\" ret=%lx",m,unsigned(w),b,(unsigned long)r);}
  else MfLog("movie_msg m=%x w=%x l=%lx ret=%lx",m,unsigned(w),(unsigned long)l,(unsigned long)r);}
 return r;}
static BOOL WINAPI MovieTraceDestroy(HWND h){bool mv=h&&h==movieWnd;if(mv)MfLog("movie_destroy polls=%llu focus=%s",(unsigned long long)movieTraceModePolls,GetFocus()==h?"movie":GetFocus()==Game()?"game":GetFocus()?"other":"none");BOOL ok=DestroyWindow(h);if(mv){movieTraceLastMode=-2;movieTraceModePolls=0;}return ok;}
static void MovieTraceParent(UINT m,WPARAM w,LPARAM l){if(m>=0x4c8&&m<=0x4cd&&MovieTrace())MfLog("movie_notify m=%x w=%x l=%lx",m,unsigned(w),(unsigned long)l);}
static void MfTest(int op,LPARAM lp){
 if(op==250){MfPlayer*p=mfCur;if(!p){RECT r{};bool w=movieWnd&&IsWindow(movieWnd);if(w)GetWindowRect(movieWnd,&r);MfLog("mf_state active=0 on=%d plays=%llu movie_wnd=%d wnd=%ld,%ld,%ld,%ld",int(MfOn()),(unsigned long long)mfPlays,int(w),r.left,r.top,r.right,r.bottom);return;}
  double t=0;{std::lock_guard<std::mutex> g(p->mu);t=p->eng->GetCurrentTime()*1000.0;}RECT rc{};GetWindowRect(p->wnd,&rc);
  MfLog("mf_state active=1 mode=%s ended=%d loop=%d t_ms=%.0f frames=%llu sc=%ux%u wnd=%ld,%ld,%ld,%ld plays=%llu",MfModeName(p->mode),int(p->ended.load()),int(p->loop.load()),t,(unsigned long long)p->frames,p->scW,p->scH,rc.left,rc.top,rc.right,rc.bottom,(unsigned long long)mfPlays);}
 else if(op==251){if(mfCur){mfCur->shotReq=int(lp);mfCur->redraw=true;SetEvent(mfCur->wake);}else MfLog("mf_shot k=%d ok=0 why=no_player",int(lp));}
 else if(op==252){DWORD hc=0;GetProcessHandleCount(GetCurrentProcess(),&hc);DWORD threads=0;HANDLE s=CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD,0);
  if(s!=INVALID_HANDLE_VALUE){THREADENTRY32 te{};te.dwSize=sizeof te;if(Thread32First(s,&te))do{if(te.th32OwnerProcessID==GetCurrentProcessId())threads++;}while(Thread32Next(s,&te));CloseHandle(s);}
  PROCESS_MEMORY_COUNTERS_EX pm{};pm.cb=sizeof pm;K32GetProcessMemoryInfo(GetCurrentProcess(),(PROCESS_MEMORY_COUNTERS*)&pm,sizeof pm);
  MfLog("mf_res handles=%lu gdi=%lu user=%lu threads=%lu private_kb=%zu active=%d movie_wnd=%d",hc,GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS),GetGuiResources(GetCurrentProcess(),GR_USEROBJECTS),threads,pm.PrivateUsage/1024,int(mfCur!=nullptr),int(movieWnd!=nullptr));}
 else if(op==253){HWND m=movieWnd&&IsWindow(movieWnd)?movieWnd:nullptr;RECT rc{};if(m)GetClientRect(m,&rc);LPARAM at=MAKELPARAM(rc.right/2,rc.bottom/2);
  if(m){PostMessageW(m,WM_LBUTTONDOWN,MK_LBUTTON,at);PostMessageW(m,WM_LBUTTONUP,0,at);}MfLog("mf_click_movie ok=%d",int(m!=nullptr));}}
