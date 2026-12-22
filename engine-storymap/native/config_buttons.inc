// The config screen's own plain buttons (owner drawn as 「CG·메뉴」, shown only while its loop runs: ReviewButtonWanted):
//   「이야기 흐름」 (510,574): the map's menu command (0x7e43, handled as F11);
//   「기록 점프: 묻기 / 바로」 (318,574, where the 연표 look button was; 11-25, the user: 「두번 다시 묻지 않아도 옵션에서 다시
//   묻게 할 수 있어?」): the 기록's 「이 대사로 돌아갈까요?」 on or off (backlog.inc, backlog.ini).
static bool BacklogAsks();static void BacklogSetAsks(bool);   // backlog.inc
// Ordinary PAUSE only. Replay, sample voices, auto, skip and scripted stops use the original handler.
static void (__cdecl *originalVoiceStop)();
static bool VoiceCutRead(){
 const std::wstring path=std::wstring(root)+L"\\voicecut.ini";
 return GetPrivateProfileIntW(L"voice",L"cut",1,path.c_str())!=0;
}
static bool& VoiceCut(){
 static bool enabled=VoiceCutRead();
 return enabled;
}
static const wchar_t* VoiceCutLabel(){
 return VoiceCut()?L"보이스컷 ON  ·  끊기":L"보이스컷 OFF  ·  계속 듣기";
}
static void ToggleVoiceCut(){
 bool next=!VoiceCut();
 const std::wstring path=std::wstring(root)+L"\\voicecut.ini";
 const std::wstring tmp=path+L"."+std::to_wstring(GetCurrentProcessId())+L".tmp";
 HANDLE f=CreateFileW(tmp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
 bool ok=false;
 if(f!=INVALID_HANDLE_VALUE){
  const char* data=next?"[voice]\r\ncut=1\r\n":"[voice]\r\ncut=0\r\n";
  DWORD size=DWORD(strlen(data)),written=0;
  ok=WriteFile(f,data,size,&written,nullptr)&&written==size&&FlushFileBuffers(f);
  ok=CloseHandle(f)&&ok;
  if(ok)ok=MoveFileExW(tmp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=FALSE;
  if(!ok)DeleteFileW(tmp.c_str());
 }
 if(!ok){MessageBoxW(Game(),L"보이스컷 설정을 저장하지 못했습니다.",TITLE_KO,MB_OK|MB_ICONERROR);return;}
 VoiceCut()=next;
 if(logFile&&perf){fprintf(logFile,"voicecut setting=%d\n",int(next));fflush(logFile);}
}
// Match the surrounding bytecode as well as the return offset in both 1.4 editions.
template<size_t N>
static bool VoiceCutAt(uintptr_t offset,const unsigned char (&signature)[N]){
 const auto task=*(const uintptr_t**)0x56e1a4;
 if(!task||!*task)return false;
 const uintptr_t ip=*task,script=((uintptr_t(__cdecl*)(uintptr_t))0x40a640)(ip);
 if(!script||ip-*(const uintptr_t*)(script+0xa4)!=offset)return false;
 return offset>=12&&*(const uint32_t*)(script+0x90)>=offset-12+N
     &&memcmp((const void*)(ip-12),signature,N)==0;
}
static bool VoiceCutDialogue(){
 static const unsigned char stopAndEnd[]={
  0x3a,0x08,0x89,0x07, 0x35,0x08,0x69,0xed,0xd6,0x05,0,0,
  0x3a,0x08,0x8a,0x07, 0x01,0x08,0x0a,0,'V','O','I','C','E','_','E','N','D',0};
 return VoiceCutAt(0xd2b9,stopAndEnd);
}
// Read the fast-mode flags without polling the engine, which can consume an input.
// Shift/Caps Lock only skip a line that was already read. A pending key on unread
// text must not prevent a real click from keeping the voice.
static bool VoiceCutSkipping(){
 const bool readSkip=*(int*)0x49489c&&(*(int*)0x494898||*(int*)0x4e9df0);
 return fcLoading||flowFast.value||*(int*)0x494894||(!*(int*)0x4948ac&&readSkip);
}
static int carriedVoice=0;
static int (__cdecl *originalVoiceWait)();
static int __cdecl VoiceCutWait(){
 int& channel=*(int*)0x569618;
 // Only yazlib's voice_wait_skip after a manual PAUSE on this very clip.
 // A new voice, a timed scene before PAUSE, and auto mode still wait normally.
 static const unsigned char waitSkip[]={
  0x3a,0x08,0x1c,0x02, 0x35,0x08,0xc7,0x72,0xf6,0xd1,0,0,
  0x3a,0x08,0x1d,0x02, 0x44,0x08,0x44,0x08,0x3a,0x08,0x1e,0x02};
 if(!carriedVoice||channel!=carriedVoice||VoiceCut()||AutoOn()||blOpen||
    VoiceCutSkipping()||!VoiceCutAt(0x234e,waitSkip))return originalVoiceWait();
 // Let the VM finish its wait through the normal no-voice path. The mixer keeps
 // playing the old clip, and the next voice still owns stopping it.
 const int saved=channel;
 carriedVoice=0;
 channel=0;
 const int result=originalVoiceWait();
 if(!channel)channel=saved;
 if(logFile&&perf){fprintf(logFile,"voicecut previous_wait handle=%d result=%d\n",saved,result);fflush(logFile);}
 return result;
}
static void __cdecl VoiceCutStop(){
 const int h=*(int*)0x569618;
 const bool automatic=AutoOn();
 const bool skipping=VoiceCutSkipping();
 bool manual=false;
 bool keep=false;
 if(h&&!VoiceCut()&&!automatic&&!skipping&&!blOpen&&VoiceCutDialogue()){
  const auto ret=VarOf(0xcaceeb7fu),sel=VarOf(0x405ba90fu),force=VarOf(0x47c73c5du);
  // lclick, mclick and forward scroll all submit (2,-1). Menu commands have their own ids.
  manual=sel&&sel->value==2&&ret&&ret->value==-1&&(!force||!force->value);
  keep=manual&&((int(__cdecl*)(int))0x447bd0)(h)==1;
 }
 if(logFile&&perf&&h){
  fprintf(logFile,"voicecut enabled=%d handle=%d keep=%d auto=%d skip=%d manual=%d\n",int(VoiceCut()),h,int(keep),int(automatic),int(skipping),int(manual));
  fflush(logFile);
 }
 carriedVoice=keep?h:0;
 if(!keep){originalVoiceStop();return;}
 // Retain the live channel. The next voice takes it over in 0x4332c0.
 // Keep $voice_stop's volume reset and VM result. The script still dispatches VOICE_END.
 *(int*)0x47f78c=1000;
 ((void(__cdecl*)(int))0x41c760)(0);
}

struct ConfigButton{UINT id;int x,y,w,h;const wchar_t*(*label)();bool(*lit)();void(*press)();HWND hwnd;WNDPROC old;HFONT lastFont;};
static const wchar_t* BacklogAskLabel(){return BacklogAsks()?L"기록 점프: 묻고 가기":L"기록 점프: 바로 가기";}
static ConfigButton configButtons[]={
 {0x7e49,126,574,165,24,VoiceCutLabel,[]{return VoiceCut();},ToggleVoiceCut,nullptr,nullptr,nullptr},
 {0x7e43,510,574,165,24,[]{return L"이야기 흐름";},[]{return false;},nullptr,nullptr,nullptr,nullptr},
 {0x7e48,318,574,165,24,BacklogAskLabel,[]{return BacklogAsks();},[]{BacklogSetAsks(!BacklogAsks());},nullptr,nullptr,nullptr},
};
static LRESULT CALLBACK ConfigButtonProc(HWND h,UINT m,WPARAM w,LPARAM l){WNDPROC old=nullptr;for(auto&b:configButtons)if(b.hwnd==h)old=b.old;if(!old)return DefWindowProcW(h,m,w,l);
 if((m==WM_KEYDOWN||m==WM_KEYUP||m==WM_SYSKEYDOWN||m==WM_SYSKEYUP)&&w!=VK_SPACE)return SendMessageW(GetParent(h),m,w,l);auto r=CallWindowProcW(old,h,m,w,l);
 if((m==WM_LBUTTONUP||m==WM_CAPTURECHANGED||m==WM_CANCELMODE)&&GetFocus()==h)SetFocus(GetParent(h));return r;}
static void SyncConfigButtons(){bool wanted=ReviewButtonWanted();
 if(!wanted){for(auto&b:configButtons)if(b.hwnd&&(GetWindowLongW(b.hwnd,GWL_STYLE)&WS_VISIBLE)){HWND parent=Game();if(parent&&GetFocus()==b.hwnd)SetFocus(parent);ShowWindow(b.hwnd,SW_HIDE);}return;}
 HWND parent=Game();if(!parent)return;auto v=Viewport(parent);
 for(auto&b:configButtons){
  if(!b.hwnd){b.hwnd=CreateWindowExW(0,L"BUTTON",b.label(),WS_CHILD|WS_TABSTOP|BS_OWNERDRAW,0,0,1,1,parent,(HMENU)(UINT_PTR)b.id,GetModuleHandleW(nullptr),nullptr);if(b.hwnd)b.old=(WNDPROC)SetWindowLongPtrW(b.hwnd,GWLP_WNDPROC,(LONG_PTR)ConfigButtonProc);}if(!b.hwnd)continue;
  int x=v.x+MulDiv(b.x,v.w,800),y=v.y+MulDiv(b.y,v.h,600),w=MulDiv(b.w,v.w,800),h=MulDiv(b.h,v.h,600);RECT r{};GetWindowRect(b.hwnd,&r);MapWindowPoints(nullptr,parent,(POINT*)&r,2);
  if(r.left!=x||r.top!=y||r.right-r.left!=w||r.bottom-r.top!=h){SetWindowPos(b.hwnd,HWND_TOP,x,y,w,h,SWP_NOACTIVATE);int cut=std::max(3,h/5);POINT pts[]={{cut,0},{w-cut,0},{w,h/2},{w-cut,h},{cut,h},{0,h/2}};auto region=CreatePolygonRgn(pts,6,WINDING);if(region&&!SetWindowRgn(b.hwnd,region,TRUE))DeleteObject(region);}
  if(reviewFont&&b.lastFont!=reviewFont){SendMessageW(b.hwnd,WM_SETFONT,(WPARAM)reviewFont,FALSE);b.lastFont=reviewFont;}
  if(!(GetWindowLongW(b.hwnd,GWL_STYLE)&WS_VISIBLE))ShowWindow(b.hwnd,SW_SHOWNOACTIVATE);}}
static void DrawConfigButton(const ConfigButton&b,const DRAWITEMSTRUCT* di){int saved=SaveDC(di->hDC);RECT r=di->rcItem;auto brush=CreateSolidBrush((di->itemState&ODS_SELECTED)?RGB(126,57,70):b.lit()?RGB(103,37,54):RGB(48,24,36));
 auto pen=CreatePen(PS_SOLID,std::max<int>(1,r.bottom/25),RGB(185,128,135));FillRect(di->hDC,&r,brush);auto ob=SelectObject(di->hDC,brush),op=SelectObject(di->hDC,pen);int cut=std::max<int>(3,r.bottom/5);
 POINT pts[]={{cut,1},{r.right-cut-1,1},{r.right-1,r.bottom/2},{r.right-cut-1,r.bottom-1},{cut,r.bottom-1},{1,r.bottom/2}};Polygon(di->hDC,pts,6);SelectObject(di->hDC,op);SelectObject(di->hDC,ob);DeleteObject(pen);DeleteObject(brush);
 if(reviewFont)SelectObject(di->hDC,reviewFont);SetBkMode(di->hDC,TRANSPARENT);SetTextColor(di->hDC,RGB(249,228,214));DrawTextW(di->hDC,b.label(),-1,&r,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
 if(di->itemState&ODS_FOCUS){InflateRect(&r,-cut,-4);DrawFocusRect(di->hDC,&r);}RestoreDC(di->hDC,saved);}
// the game window's messages for them (Layout): drawing, and a press of one with its own action (the map's goes on as its command)
static bool ConfigButtonMessage(HWND h,UINT msg,WPARAM wp,LPARAM lp){for(auto&b:configButtons){if(msg==WM_DRAWITEM&&wp==b.id&&lp){DrawConfigButton(b,(const DRAWITEMSTRUCT*)lp);return true;}
  if(msg==WM_COMMAND&&LOWORD(wp)==b.id&&HIWORD(wp)==BN_CLICKED&&(HWND)lp==b.hwnd&&b.press){b.press();SetWindowTextW(b.hwnd,b.label());InvalidateRect(b.hwnd,nullptr,FALSE);SetFocus(h);return true;}}return false;}
