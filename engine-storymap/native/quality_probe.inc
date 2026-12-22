static void CaptureQuality(unsigned id){
 SettleAll();Bitmap*b=*(Bitmap**)0x56a6a8;if(!Valid(b))return;auto*s=Get(b,{0,0,b->w,b->h},true);if(!s)return;
 if(gpuOn&&s->gMain.Valid()){GpuReadback(s->gMain,s->pixels,s->b.pitch);s->b.pixels=s->pixels.data();}
 wchar_t path[MAX_PATH];swprintf_s(path,L"%s\\qa",root);CreateDirectoryW(path,nullptr);
 auto save=[&](const wchar_t*suffix,const void*p,int width,int height,int pitch,int bpp){swprintf_s(path,L"%s\\qa\\quality-%02u-%s.bmp",root,id,suffix);FILE*f=nullptr;if(_wfopen_s(&f,path,L"wb")||!f)return;BITMAPINFOHEADER info{sizeof(BITMAPINFOHEADER),width,-height,1,WORD(bpp),BI_RGB,DWORD(pitch*height),0,0,0,0};BITMAPFILEHEADER head{};head.bfType=0x4d42;head.bfOffBits=sizeof(head)+sizeof(info);head.bfSize=head.bfOffBits+info.biSizeImage;fwrite(&head,sizeof(head),1,f);fwrite(&info,sizeof(info),1,f);fwrite(p,1,info.biSizeImage,f);fclose(f);};
 save(L"hd",s->pixels.data(),s->b.w,s->b.h,s->b.pitch,24);save(L"base",b->pixels,b->w,b->h,b->pitch,24);
 RECT cr{};GetClientRect(Game(),&cr);auto v=Viewport(Game());HDC screen=GetDC(Game()),dc=CreateCompatibleDC(screen);BITMAPINFO bi{};bi.bmiHeader={sizeof(BITMAPINFOHEADER),cr.right,-cr.bottom,1,32,BI_RGB};void*p=nullptr;HBITMAP bitmap=CreateDIBSection(dc,&bi,DIB_RGB_COLORS,&p,nullptr,0);auto prev=SelectObject(dc,bitmap);PatBlt(dc,0,0,cr.right,cr.bottom,BLACKNESS);int out=0;ScaledPresent(dc,v.x,v.y,v.w,v.h,0,0,b->w,b->h,s,DIB_RGB_COLORS,SRCCOPY,&out);   // what is presented
 // Compare cached partial update with an independent full Fant resample of the same native backing.
 std::vector<HWND> buttons{reviewButton,qualityButton};
 for(const auto& item:configButtons)buttons.push_back(item.hwnd);
 for(HWND child:buttons)if(child&&(GetWindowLongW(child,GWL_STYLE)&WS_VISIBLE)){
  const wchar_t* label=child==qualityButton?QualityLabel():reviewEnabled?L"개방 취소  ·  현재 켜짐":L"모든 콘텐츠 개방  ·  현재 꺼짐";
  for(const auto& item:configButtons)if(item.hwnd==child)label=item.label();
  HDC textDC=GetDC(child);auto previousFont=SelectObject(textDC,reviewFont);SIZE size{};GetTextExtentPoint32W(textDC,label,int(wcslen(label)),&size);SelectObject(textDC,previousFont);ReleaseDC(child,textDC);RECT r{};GetClientRect(child,&r);fprintf(logFile,"option_label id=%d width=%ld height=%ld button=%ld,%ld fit=%d\n",GetDlgCtrlID(child),size.cx,size.cy,r.right,r.bottom,size.cx<r.right-12&&size.cy<r.bottom);}
 bool identical=false;Microsoft::WRL::ComPtr<IWICBitmap> input;Microsoft::WRL::ComPtr<IWICBitmapScaler> scaler;HRESULT hr=wic->CreateBitmapFromMemory(s->b.w,s->b.h,GUID_WICPixelFormat24bppBGR,s->b.pitch,UINT(s->pixels.size()),s->pixels.data(),&input);if(SUCCEEDED(hr))hr=wic->CreateBitmapScaler(&scaler);if(SUCCEEDED(hr))hr=scaler->Initialize(input.Get(),v.w,v.h,WICBitmapInterpolationModeFant);std::vector<BYTE> expected(outputCache.pixels.size());if(SUCCEEDED(hr))hr=scaler->CopyPixels(nullptr,(v.w*3+3)&~3,UINT(expected.size()),expected.data());if(SUCCEEDED(hr))identical=expected==outputCache.pixels;
 for(HWND child:buttons)if(child&&(GetWindowLongW(child,GWL_STYLE)&WS_VISIBLE)){RECT r{};GetWindowRect(child,&r);MapWindowPoints(nullptr,Game(),(POINT*)&r,2);int state=SaveDC(dc);SetViewportOrgEx(dc,r.left,r.top,nullptr);HRGN shape=CreateRectRgn(0,0,0,0);if(shape&&GetWindowRgn(child,shape)!=ERROR){OffsetRgn(shape,r.left,r.top);SelectClipRgn(dc,shape);}if(shape)DeleteObject(shape);   // a shaped button (the 연표 switch) prints as it shows
 SendMessageW(child,WM_PRINTCLIENT,(WPARAM)dc,PRF_CLIENT|PRF_ERASEBKGND);RestoreDC(dc,state);}
 // 12-10 (네이티브): the frame as GpuPresentFrame draws it now (present); with RECON_QA_SIZE=WxH also both looks at that size
 // (native = 네이티브, fant = 원본·4K) and the 4x page with its picture/text flag in alpha (page.bgra, raw), its counts logged.
 if(gpuOn&&s->gMain.Valid()){std::vector<uint8_t> shown;if(GpuReadbackScaledBGRA(s->gMain,v.w,v.h,shown,NativeShown()))save(L"present",shown.data(),v.w,v.h,v.w*4,32);
  wchar_t qs[32]{};int qw=0,qh=0;if(GetEnvironmentVariableW(L"RECON_QA_SIZE",qs,32)&&swscanf_s(qs,L"%dx%d",&qw,&qh)==2&&qw>0&&qh>0&&qw<=8192&&qh<=8192){
   bool nfUsed=false;if(GpuReadbackScaledBGRA(s->gMain,qw,qh,shown,true)){nfUsed=nfLastUsed;save(L"native",shown.data(),qw,qh,qw*4,32);}if(GpuReadbackScaledBGRA(s->gMain,qw,qh,shown,false))save(L"fant",shown.data(),qw,qh,qw*4,32);
   // 1.4 cunny (tests): native above is the upscaler's picture when it ran (nfUsed); linear = the 12-10 네이티브 of the same page. RECON_QA_CUNNY=1: also
   // the upscaler's textures of that run, raw (nfk/nfa 1x RGBA: colour + class in alpha, nfu 4x RGBA: CuNNy, nfm 4x BGRA: merged). =2: then one run
   // that compares with nothing (what this frame alone gives, not what was kept from frames before), saved as fresh and its textures as *-fresh.
   wchar_t qc[8]{};int nfDump=GetEnvironmentVariableW(L"RECON_QA_CUNNY",qc,8)?_wtoi(qc):0;
   auto nfSave=[&](const wchar_t*tail){const wchar_t*names[4]={L"nfk",L"nfa",L"nfu",L"nfm"};const wchar_t*ext[4]={L"rgba",L"rgba",L"rgba",L"bgra"};
    for(int k=0;k<4;k++){std::vector<uint8_t> raw;int rw=0,rh=0;if(!NfDump(k,raw,rw,rh))continue;swprintf_s(path,L"%s\\qa\\quality-%02u-%s%s.%s",root,id,names[k],tail,ext[k]);FILE*f=nullptr;if(!_wfopen_s(&f,path,L"wb")&&f){fwrite(raw.data(),1,raw.size(),f);fclose(f);}}};
   if(nfUsed){if(GpuReadbackScaledBGRA(s->gMain,qw,qh,shown,true,true))save(L"linear",shown.data(),qw,qh,qw*4,32);if(nfDump>0)nfSave(L"");
    if(nfDump==2){nfPrev=false;if(GpuReadbackScaledBGRA(s->gMain,qw,qh,shown,true)&&nfLastUsed){save(L"fresh",shown.data(),qw,qh,qw*4,32);nfSave(L"-fresh");}}}
   fprintf(logFile,"native_filter_capture id=%u used=%d active=%d seq=%llu dump=%d\n",id,int(nfUsed),int(NfActive()),nfSeq,nfDump);
   std::vector<uint8_t> page;if(GpuReadbackBGRA(s->gMain,page)){swprintf_s(path,L"%s\\qa\\quality-%02u-page.bgra",root,id);FILE*f=nullptr;if(!_wfopen_s(&f,path,L"wb")&&f){fwrite(page.data(),1,page.size(),f);fclose(f);}
    size_t text=0,pic=0,mixed=0;for(size_t i=3;i<page.size();i+=4){uint8_t a=page[i];if(a==0)text++;else if(a==255)pic++;else mixed++;}
    int pw=s->gMain.w,ph=s->gMain.h;unsigned blocks=0,one=0;for(int by=0;by+4<=ph;by+=4)for(int bx=0;bx+4<=pw;bx+=4){blocks++;const uint8_t*c=&page[(size_t(by)*pw+bx)*4];bool same=c[3]==255;for(int y=0;y<4&&same;y++)for(int x=0;x<4&&same;x++){const uint8_t*t=&page[(size_t(by+y)*pw+bx+x)*4];same=t[0]==c[0]&&t[1]==c[1]&&t[2]==c[2]&&t[3]==255;}one+=same;}
    fprintf(logFile,"native_flags id=%u page=%dx%d text=%zu picture=%zu mixed=%zu blocks_picture=%u/%u\n",id,pw,ph,text,pic,mixed,one,blocks);}}}
 GdiFlush();save(L"output",p,cr.right,cr.bottom,cr.right*4,32);SelectObject(dc,prev);DeleteObject(bitmap);DeleteDC(dc);ReleaseDC(Game(),screen);
 fprintf(logFile,"quality_capture id=%u cg4k=%d config=%d cache_exact=%d viewport=%d,%d,%d,%d memory=%llu shadows=%u native=%d gpu_native=%d cunny=%d\n",id,cg4k,ReviewButtonWanted(),identical,v.x,v.y,v.w,v.h,used,unsigned(shadows.size()),int(NativeShown()),int(gpuNative),int(NfActive()));fflush(logFile);
}

static void ProbeVariantMask(){auto make24=(Bitmap*(__cdecl*)(int,int,int))0x43b320;auto make8=(Bitmap*(__cdecl*)(int,int,int))0x43b340;Bitmap*a=make24(8,8,0),*b=make24(8,8,0);a->mask=make8(8,8,0);b->mask=make8(8,8,0);memset(a->pixels,100,a->pitch*a->h);memset(b->pixels,40,b->pitch*b->h);memset(a->mask->pixels,128,a->mask->pitch*a->mask->h);memset(b->mask->pixels,128,b->mask->pitch*b->mask->h);Box box{0,0,8,8};auto sa=Get(a,box,true);Get(b,box,true);EnsureAlternate(sa);Mask(a,&box,b,&box,0);auto sb=shadows[b].get();auto m=sb->maskShadow;
 if(gpuOn&&m){GpuReadback(m->gMain,m->pixels,m->b.pitch);if(m->hasAlt)GpuReadback(m->gAlt,m->alternate,m->b.pitch);}
 int primary=m->pixels[0],alternate=m->alternate[0],base=b->mask->pixels[0];bool ok=primary==alternate&&primary==base;fprintf(logFile,"variant_mask primary=%d alternate=%d base=%d pass=%d\n",primary,alternate,base,ok);fflush(logFile);for(Bitmap*p:{a,b}){auto mask=p->mask;p->mask=nullptr;Free(mask,1);Free(p,1);}}
