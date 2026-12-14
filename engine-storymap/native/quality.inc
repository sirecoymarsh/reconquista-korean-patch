static HWND qualityButton=nullptr;static WNDPROC oldQualityProc=nullptr;static const UINT QUALITY_ID=0x7e44;
static LRESULT CALLBACK QualityProc(HWND h,UINT m,WPARAM w,LPARAM l){if((m==WM_KEYDOWN||m==WM_KEYUP||m==WM_SYSKEYDOWN||m==WM_SYSKEYUP)&&w!=VK_SPACE)return SendMessageW(GetParent(h),m,w,l);auto r=CallWindowProcW(oldQualityProc,h,m,w,l);if((m==WM_LBUTTONUP||m==WM_CAPTURECHANGED||m==WM_CANCELMODE)&&GetFocus()==h)SetFocus(GetParent(h));return r;}
// Without the 고화질 묶음 there is nothing to switch to: the button says so and a press tells where to get it (11-25: a copy
// without it said 「화질 전환 불가 · 재실행」, as if a restart would help).
// 12-10: three choices, 원본 → 네이티브 → 4K. 원본 = the 1x pictures as point-enlarged 4x pixels (the old 「기본」); 네이티브 =
// the same 1x pictures enlarged linearly at Present (at once: nothing to prepare); 4K = the 고화질 묶음 swapped in (as before).
// Without the 묶음 the press after 네이티브 tells where to get 4K and comes back to 원본. Labels measured with the game's font
// (native13\label_width.py): the longest, 「CG·메뉴: 네이티브 (4K 없음)」, is 152 px of the 153 the probe allows at 800x600.
// 12-15 (사용자): the labels say what each does — 원본 / 실시간 업스케일링 (네이티브: CuNNy, 1.4) / 리마스터된 애셋 (4K).
// The longest, 「CG·메뉴: 실시간 업스케일링」, is 150 px of the 153; no suffix fits after it, so without the 묶음 the labels
// are the same and only the press after 실시간 업스케일링 says that the remastered pictures are not there.
static int QualityMode(){return hdPack&&cgDesired?2:cgNative?1:0;}
static const wchar_t* QualityLabel(){static const wchar_t*const pack[]={L"CG·메뉴: 원본",L"CG·메뉴: 실시간 업스케일링",L"CG·메뉴: 리마스터된 애셋"},*const none[]={L"CG·메뉴: 원본",L"CG·메뉴: 실시간 업스케일링",L"CG·메뉴: 원본"};return !hdPack?none[QualityMode()]:cgApplyFailed?L"화질 전환 불가 · 재실행":pack[QualityMode()];}
static void QualityStatus(){if(qualityButton){SetWindowTextW(qualityButton,QualityLabel());InvalidateRect(qualityButton,nullptr,FALSE);}}
static HFONT qualityLastFont=nullptr;
static void SyncQualityButton(){if(!ReviewButtonWanted()){if(qualityButton&&(GetWindowLongW(qualityButton,GWL_STYLE)&WS_VISIBLE)){HWND parent=Game();if(parent&&GetFocus()==qualityButton)SetFocus(parent);ShowWindow(qualityButton,SW_HIDE);}return;}
 HWND parent=Game();if(!parent)return;
 if(!qualityButton){qualityButton=CreateWindowExW(0,L"BUTTON",QualityLabel(),WS_CHILD|WS_TABSTOP|BS_OWNERDRAW,0,0,1,1,parent,(HMENU)(UINT_PTR)QUALITY_ID,GetModuleHandleW(nullptr),nullptr);if(qualityButton)oldQualityProc=(WNDPROC)SetWindowLongPtrW(qualityButton,GWLP_WNDPROC,(LONG_PTR)QualityProc);}if(!qualityButton)return;if(cgApplyFailed){wchar_t label[64]{};GetWindowTextW(qualityButton,label,64);if(wcscmp(label,QualityLabel()))QualityStatus();}
 auto v=Viewport(parent);int x=v.x+MulDiv(205,v.w,800),y=v.y+MulDiv(55,v.h,600),w=MulDiv(165,v.w,800),h=MulDiv(25,v.h,600);RECT r{};GetWindowRect(qualityButton,&r);MapWindowPoints(nullptr,parent,(POINT*)&r,2);
 if(r.left!=x||r.top!=y||r.right-r.left!=w||r.bottom-r.top!=h){SetWindowPos(qualityButton,HWND_TOP,x,y,w,h,SWP_NOACTIVATE);int cut=std::max(3,h/5);POINT pts[]={{cut,0},{w-cut,0},{w,h/2},{w-cut,h},{cut,h},{0,h/2}};auto region=CreatePolygonRgn(pts,6,WINDING);if(region&&!SetWindowRgn(qualityButton,region,TRUE))DeleteObject(region);}
 if(reviewFont&&qualityLastFont!=reviewFont){SendMessageW(qualityButton,WM_SETFONT,(WPARAM)reviewFont,FALSE);qualityLastFont=reviewFont;}
 if(!(GetWindowLongW(qualityButton,GWL_STYLE)&WS_VISIBLE))ShowWindow(qualityButton,SW_SHOWNOACTIVATE);
}
static void DrawQualityButton(const DRAWITEMSTRUCT* di){int saved=SaveDC(di->hDC);RECT r=di->rcItem;auto brush=CreateSolidBrush((di->itemState&ODS_SELECTED)?RGB(126,57,70):hdPack&&cg4k?RGB(103,37,54):NativeShown()?RGB(76,31,45):RGB(48,24,36));auto pen=CreatePen(PS_SOLID,std::max<int>(1,r.bottom/25),RGB(185,128,135));FillRect(di->hDC,&r,brush);auto ob=SelectObject(di->hDC,brush),op=SelectObject(di->hDC,pen);int cut=std::max<int>(3,r.bottom/5);POINT pts[]={{cut,1},{r.right-cut-1,1},{r.right-1,r.bottom/2},{r.right-cut-1,r.bottom-1},{cut,r.bottom-1},{1,r.bottom/2}};Polygon(di->hDC,pts,6);SelectObject(di->hDC,op);SelectObject(di->hDC,ob);DeleteObject(pen);DeleteObject(brush);if(reviewFont)SelectObject(di->hDC,reviewFont);SetBkMode(di->hDC,TRANSPARENT);SetTextColor(di->hDC,RGB(249,228,214));DrawTextW(di->hDC,QualityLabel(),-1,&r,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);if(di->itemState&ODS_FOCUS){InflateRect(&r,-cut,-4);DrawFocusRect(di->hDC,&r);}RestoreDC(di->hDC,saved);}
static bool SaveQuality(bool want4k,bool native){wchar_t path[MAX_PATH],tmp[MAX_PATH];swprintf_s(path,L"%s\\cg-quality.ini",root);swprintf_s(tmp,L"%s\\cg-quality.ini.new",root);FILE*f=nullptr;bool ok=_wfopen_s(&f,tmp,L"wb")==0&&f;
 if(ok){char data[64];int n=sprintf_s(data,"[graphics]\r\ncg_4k=%d\r\ncg_native=%d\r\n",int(want4k),int(native));ok=n>0&&fwrite(data,1,size_t(n),f)==size_t(n);ok=fclose(f)==0&&ok;if(ok)ok=MoveFileExW(tmp,path,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=FALSE;}
 if(!ok){DeleteFileW(tmp);MessageBoxW(Game(),L"화질 설정을 저장하지 못했습니다.",TITLE_KO,MB_OK|MB_ICONERROR);}return ok;}
static void ToggleQuality(){if(hdPack&&cgApplyFailed){if(!probe)MessageBoxW(Game(),L"화질 전환에 필요한 이미지를 준비하지 못했습니다.\n진행 내용을 저장하고 게임을 다시 실행해 주세요.",L"CG·메뉴 화질",MB_OK|MB_ICONERROR);return;}
 int mode=QualityMode();bool want4k=cgDesired,native=cgNative,tell=false;
 if(mode==0)native=true;                                              // 원본 → 네이티브: Present only, at once
 else if(mode==1){native=false;if(hdPack)want4k=true;else tell=true;}  // 네이티브 → 4K; without the 묶음 back to 원본, and say where 4K is
 else{want4k=false;native=false;}                                     // 4K → 원본
 if(!SaveQuality(want4k,native))return;
 if(want4k!=cgDesired){cgDesired=want4k;cgPending=cgDesired!=cg4k;cgRetries=0;cgRetryAt=0;}cgNative=native;
 if(AltWant()!=cg4k)cgPending=true;   // 12-15: without the 묶음, 실시간 업스케일링 shows the 4K layer (the native-title pictures)
 SetWindowTextW(qualityButton,QualityLabel());InvalidateRect(qualityButton,nullptr,FALSE);if(HWND g=Game())InvalidateRect(g,nullptr,FALSE);
 if(logFile){fprintf(logFile,"cg_option quality=%s pending=%d native=%d\n",QualityMode()==2?"4k":QualityMode()==1?"native":"base",int(cgPending),int(NativeShown()));fflush(logFile);}
 if(tell&&!probe)MessageBoxW(Game(),L"리마스터된 애셋을 보려면 고화질 묶음(4K 그림)을 설치해야 합니다.\n지금은 원본으로 돌아갑니다.",L"CG·메뉴 화질",MB_OK|MB_ICONINFORMATION);
}
