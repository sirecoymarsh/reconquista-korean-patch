// Music-room lyric display. Starts on the room's assets or its pause variable. VM data is read only.
namespace rkplayer {
using rkvoice::RKLine;
#include "gallery.inc"
static const UINT change=WM_APP+562;
static const UINT_PTR timer=0x7d5c;
static bool active=false,paused=false,haveClip=false;
static int track=0,previousHandle=0,lastPage=0;
static ULONGLONG zero=0,hold=0;
static POINT lastPt{};static SIZE lastDim{};
static void log(const char *event,int m=0){
 if(logFile&&perf){fprintf(logFile,"subtitle_room state=%s track=%d page=%d t=%d tick=%llu\n",event,track,lastPage,m,GetTickCount64());LogFlush();}
}
static void hide(){
 if(!rkvoice::current&&rkvoice::pane&&IsWindow(rkvoice::pane))ShowWindow(rkvoice::pane,SW_HIDE);
 lastPage=0;
}
static void dismiss(HWND h){
 if(!active)return;
 KillTimer(h,timer);active=paused=haveClip=false;hold=0;previousHandle=0;hide();log("leave");track=0;
}
static void asset(uint32_t k){
 switch(k){
 case 0xc4e560a7u:case 0x15390089u:case 0x0c773402u:if(HWND h=Game())PostMessageW(h,change,1,0);break;
 case 0xef1f6a40u: // title1_off.rct
 case 0x1e6c5001u: // title1_on.rct
 case 0xd6925685u: // title2_off.rct
 case 0x90e357e2u: // title2_on.rct
 case 0xc1e942c6u: // title3_off.rct
 case 0x5c49577cu: // title3_on.rct
 case 0xfeb66348u: // extra_off.rct
 case 0xb66e04dau: // extra_on.rct
 case 0xb1d5bb77u: // extra2_off.rct
 case 0x0a446979u: // extra2_on.rct
 if(active){if(HWND h=Game())PostMessageW(h,change,2,0);}break;
 default:break;
 }
}
static void pauseFlag(int pause){
 if(!active)return;
 if(HWND h=Game())PostMessageW(h,change,3,LPARAM(pause!=0));
}
static void paint(HWND h,const RKLine& ln,int when){
 if(rkvoice::current||!rkvoice::prepare(h))return;
 const View v=Viewport(h);
 if(!IsWindowVisible(h)||IsIconic(h)||v.h<80){hide();return;}
 SIZE dim{MulDiv(ln.width,v.w,3200),MulDiv(ln.height,v.h,2400)};
 POINT pt{v.x+MulDiv(v.w,396,800)-dim.cx/2,v.y+MulDiv(v.h,4,600)};
 if(!ClientToScreen(h,&pt))return;
 bool redraw=lastPage!=ln.page||lastDim.cx!=dim.cx||lastDim.cy!=dim.cy;
 if(!redraw&&pt.x==lastPt.x&&pt.y==lastPt.y&&IsWindowVisible(rkvoice::pane))return;
 if(redraw&&!rkvoice::draw(ln,pt,dim)){log("draw_error",when);hide();return;}
 HWND front=(GetWindowLongPtrW(h,GWL_EXSTYLE)&WS_EX_TOPMOST)?HWND_TOPMOST:HWND_TOP;
 SetWindowPos(rkvoice::pane,front,pt.x,pt.y,dim.cx,dim.cy,SWP_NOACTIVATE|SWP_SHOWWINDOW|SWP_NOOWNERZORDER);
 lastPt=pt;lastDim=dim;lastPage=ln.page;
 if(redraw)log("line",when);
}
static void tick(HWND h){
 if(!active)return;
 if(flowFast.value||flowWarmStage==2||!IsWindow(h)){dismiss(h);return;}
 // The same five BGM fields and channel-status reader used by the shipped seed diagnostic.
 int id=*(int*)0x569620;
 const char *file=(const char*)0x569640;
 int n=0;
 if(id&&file[0]){
  if(!_strnicmp(file,"recon_op_1c",11))n=24;
  else if(!_strnicmp(file,"recon_op_full",13))n=25;
  else if(!_strnicmp(file,"recon_ed.",9)||!_stricmp(file,"recon_ed"))n=27;
 }
 ULONGLONG now=GetTickCount64();
 if(n&&(!paused||!haveClip)){
  if(!((int(__cdecl*)(int))0x447bd0)(id))n=0;
 }
 if(n!=track||(n&&previousHandle!=id&&!paused)){
  track=n;previousHandle=id;zero=now;hold=paused?now:0;haveClip=n!=0;
  log(n?"play":"stop");
 }
 if(!n){paint(h,defaultLabel,0);return;}
 int ms=int((hold?hold:now)-zero);
 // Keep time inside the decoded clip if the game loops its active channel.
 int length=n==24?94131:n==25?259692:234408;
 if(ms>=length)ms%=length;
 // Never flash the menu help between adjacent lyric lines. Allow 320 ms for a breath.
 const RKLine *prev=nullptr;
 for(const auto &line:songs){
  if(line.tag!=n)continue;
  if(ms<line.beginMs){
   if(prev&&line.beginMs-prev->endMs<=320){paint(h,*prev,ms);return;}
   break;
  }
  if(ms<line.endMs){paint(h,line,ms);return;}
  prev=&line;
 }
 if(lastPage)hide();
}
static bool handle(HWND h,UINT m,WPARAM w,LPARAM l){
 if(m==change){
  if(w==2){dismiss(h);return true;}
  if(w==1&&!active&&!flowFast.value){
   active=true;paused=false;track=0;previousHandle=0;hold=0;lastPage=0;
   if(!SetTimer(h,timer,45,nullptr)){log("timer_error");active=false;return true;}
   log("enter");
  }
  if(w==3&&active){
   if(l&&!paused){hold=GetTickCount64();paused=true;log("pause");}
   else if(!l&&paused){if(hold)zero+=GetTickCount64()-hold;hold=0;paused=false;log("resume");}
  }
  return true;
 }
 if(!active)return false;
 if(m==WM_TIMER&&w==timer){tick(h);return true;}
 if(m==WM_DESTROY||m==WM_CLOSE||m==WM_APP+87){dismiss(h);}
 else if(m==WM_MOVE||m==WM_SIZE||m==WM_WINDOWPOSCHANGED){
  if(IsIconic(h))hide();
 }
 return false;
}
}
