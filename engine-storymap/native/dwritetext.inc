// 1.4 3단계 dwritetext (설계 7절): 4배 글리프의 덮임값만 DirectWrite 회색조로 바꾼다. RECON_OFF=dwritetext 면 예전 그대로(가로챔도 없음).
//
// 엔진 조판(1배 줄 비트맵·폭 표 0x49859c)·펜 자리·줄 조립·섞기 식(Blend4·GpuLineBlendOp, 둘 다 m=덮임+1 로 중간값을 받는다)·
// 그림자·테두리(같은 줄을 자리 바꿔 여러 번 섞기)는 그대로다. 엔진이 4배 DIB 에 TextOutA 로 그린 새 글리프를 text4k 의
// GlyphRendered 가 잡을 때(0x4141d8), 그 4배 칸(4w×4h, DIB 의 found 열부터)에 같은 글꼴 파일의 같은 글자를 DirectWrite 로 그려
// 넣는다. 자리는 그 TextOutA 의 (x,y)(IAT 0x47402c 가로챔으로 받는다)와 DC 의 정렬·TEXTMETRIC 으로:
//   em = GDI 의 셀→em 규칙(lfHeight>0 이면 lfHeight·unitsPerEm/(usWinAscent+usWinDescent), <0 이면 -lfHeight)
//   기준선 = y + tmAscent (TA_TOP), 펜 = x (TA_LEFT)
//   가로 배율 = lfWidth / (xAvgCharWidth·em/unitsPerEm) (lfWidth 는 GDI 가 가로로 늘인다는 뜻. 0 이면 1)
// 래스터: IDWriteFactory2::CreateGlyphRunAnalysis(NATURAL_SYMMETRIC, 격자 맞춤 끔, 회색조) → ALIASED_1x1 알파(8비트). 그 텍스처가
// 비면 CLEARTYPE_3x1 을 받아 세 칸 평균. 저장 규약(0xff = 빔)으로 뒤집는다.
// 글리프마다 검증: GDI 2단계 글리프(DIB < 0x80 = 잉크)와 DirectWrite(덮임 ≥ 50%)를 ±2픽셀 안에서 맞춰 보고, 가장 잘 맞는 자리의
// 불일치 화소 / GDI 잉크 화소가 문턱(0.25)을 넘으면 그 글리프는 GDI 것 그대로. 글꼴에 없는 글자(DirectWrite 글리프 0 = GDI 가 대체
// 글꼴로 그림)·굵게(thick≠0)·TextOutA 가 한 번이 아님·글꼴 파일이 다름(head 체크섬)·정렬이 TA_TOP|TA_LEFT/TA_BASELINE 아님도 GDI.
// 얼굴 이름 → 글꼴은 DwFace() 한 곳(사용자 글꼴 교체는 이번에 만들지 않는다). 4배 글리프 캐시 키(TextFontKey)에 방식이 섞여 있다.
// 엔진의 디스크 글리프 캐시(.fcd)는 1배 글리프라(엔진 커널이 GDI 4배에서 만든 것, 그대로) 두 방식이 섞일 일이 없다.
// 1배가 그대로인 4×4 칸에는 DirectWrite 를 넣지 않는다(통합 시험에서 찾음, 12-14 밤): 4배 그림자는 1배 화소가 스냅숏과 달라진
// 곳만 1배에서 다시 만든다(Nearest changedOnly). 엔진의 1배 섞기는 그 칸의 커널 값(GDI 4배 글리프 → Kernel)이 254 이상이면
// 화소를 그대로 두므로, 그런 칸에 들어간 DirectWrite 가장자리는 4배에만 남아 다음 쪽에서도 지워지지 않고 쌓였다(같은 줄을 세 번
// 그리면 가장자리 79→108→122, 같은 장면의 4배 화면이 앞에 본 글에 따라 달라짐). GDI 2단계 글리프는 잉크가 있는 칸의 커널이 늘
// 242 이하라 이 일이 없었다. 잘린 양은 dwrite 줄의 clip_px·clip_mass_pct.

static bool DwOn(){static const bool on=!Off(OFF_DWRITETEXT);return on;}
struct DwFont{bool ok=false;Microsoft::WRL::ComPtr<IDWriteFontFace> face;float em=0,sx=1,sxTm=1;int ascent=0,descent=0,upm=0,charset=-1;UINT cpg=932;double ms=0;std::string why;};
static std::unordered_map<uint32_t,DwFont> dwFonts;
static uint64_t dwGlyphs=0,dwReplaced=0,dwMismatch=0,dwFallback=0,dwFallbackHangul=0,dwThick=0,dwNoFont=0,dwNoText=0,dwMulti=0,dwBlank=0,dwBilevel=0,dwAlign=0,dwRasterFail=0;
static std::vector<float> dwRatios;static int dwShift[25]{};static double dwMs=0;static uint64_t dwClipPx=0,dwClipMass=0,dwMass=0;
static BOOL WINAPI DwTextOut(HDC dc,int x,int y,LPCSTR s,int n){
 if(textActive&&dc==*(HDC*)0x4e95dc){dwText.calls++;dwText.x=x;dwText.y=y;dwText.n=std::clamp(n,0,7);if(s)memcpy(dwText.s,s,size_t(dwText.n));}
 return TextOutA(dc,x,y,s,n);}
static uint16_t DwBE16(const unsigned char*p){return uint16_t((p[0]<<8)|p[1]);}
// GDI 의 얼굴 이름 → 사설 컬렉션(fcDWFonts, font\ 의 네 파일)의 같은 글꼴. 글꼴 파일이 같은지는 head 의 checkSumAdjustment 로 본다.
static DwFont DwFace(HDC dc,const LOGFONTA&lf){DwFont F;
 if(!FCD2DEnsureFactories()||!fcDWFonts){F.why="factory";return F;}
 wchar_t fam[LF_FACESIZE]{};MultiByteToWideChar(932,0,lf.lfFaceName,-1,fam,LF_FACESIZE);
 UINT32 idx=0;BOOL exists=FALSE;if(FAILED(fcDWFonts->FindFamilyName(fam,&idx,&exists))||!exists){F.why="family";return F;}
 Microsoft::WRL::ComPtr<IDWriteFontFamily> family;Microsoft::WRL::ComPtr<IDWriteFont> font;
 if(FAILED(fcDWFonts->GetFontFamily(idx,&family))||FAILED(family->GetFirstMatchingFont(DWRITE_FONT_WEIGHT(lf.lfWeight?lf.lfWeight:400),DWRITE_FONT_STRETCH_NORMAL,lf.lfItalic?DWRITE_FONT_STYLE_ITALIC:DWRITE_FONT_STYLE_NORMAL,&font))||FAILED(font->CreateFontFace(&F.face))){F.why="face";return F;}
 unsigned char gh[4]{},os2[80]{},hd[20]{};
 if(GetFontData(dc,0x64616568u/*'head'*/,8,gh,4)!=4||GetFontData(dc,0x322f534fu/*'OS/2'*/,0,os2,78)!=78||GetFontData(dc,0x64616568u,0,hd,20)!=20){F.why="gdi_tables";return F;}
 const void*t=nullptr;UINT32 tn=0;void*ctx=nullptr;BOOL have=FALSE;bool same=false;
 if(SUCCEEDED(F.face->TryGetFontTable(DWRITE_MAKE_OPENTYPE_TAG('h','e','a','d'),&t,&tn,&ctx,&have))&&have){same=tn>=12&&!memcmp((const unsigned char*)t+8,gh,4);F.face->ReleaseFontTable(ctx);}
 if(!same){F.why="other_file";return F;}
 int upm=DwBE16(hd+18),winA=DwBE16(os2+74),winD=DwBE16(os2+76),xAvg=int16_t(DwBE16(os2+2));
 TEXTMETRICA tm{};if(!GetTextMetricsA(dc,&tm)||upm<=0||winA+winD<=0){F.why="metrics";return F;}
 F.descent=tm.tmDescent;F.upm=upm;F.em=lf.lfHeight>0?float(double(lf.lfHeight)*upm/(winA+winD)):lf.lfHeight<0?float(-lf.lfHeight):float(tm.tmHeight-tm.tmInternalLeading);F.ascent=tm.tmAscent;
 F.sx=lf.lfWidth>0&&xAvg>0?float(double(lf.lfWidth)/(double(xAvg)*F.em/upm)):1.f;
 {LOGFONTA n=lf;n.lfWidth=0;HFONT hf=CreateFontIndirectA(&n);HDC mdc=CreateCompatibleDC(dc);TEXTMETRICA tn0{};if(hf&&mdc){HGDIOBJ o=SelectObject(mdc,hf);GetTextMetricsA(mdc,&tn0);SelectObject(mdc,o);}if(mdc)DeleteDC(mdc);if(hf)DeleteObject(hf);
  F.sxTm=lf.lfWidth>0&&tn0.tmAveCharWidth>0?float(tm.tmAveCharWidth)/float(tn0.tmAveCharWidth):1.f;}
 // TextOutA 가 바이트를 글자로 바꾸는 코드 페이지 = DC 에 실현된 글꼴의 문자 집합(엔진은 DEFAULT_CHARSET 으로 만든다)
 F.charset=GetTextCharset(dc);CHARSETINFO ci{};if(F.charset>=0&&TranslateCharsetInfo((DWORD*)(UINT_PTR)F.charset,&ci,TCI_SRCCHARSET))F.cpg=ci.ciACP;else F.cpg=CP_ACP;
 F.ok=true;return F;}
static const DwFont& DwFontFor(HDC dc){uint32_t key=TextFontKey();auto it=dwFonts.find(key);if(it!=dwFonts.end())return it->second;
 LONGLONG t0=Now();LOGFONTA lf{};HGDIOBJ f=GetCurrentObject(dc,OBJ_FONT);if(f)GetObjectA(f,sizeof lf,&lf);DwFont F=f?DwFace(dc,lf):DwFont{};if(!f)F.why="no_font";F.ms=Ms(t0);
 if(logFile){fprintf(logFile,"dwrite font key=%08x face=%s h=%ld w=%ld ok=%d why=%s em=%.3f sx=%.4f sx_tm=%.4f ascent=%d descent=%d upm=%d charset=%d cp=%u align=%u ms=%.1f\n",key,lf.lfFaceName,lf.lfHeight,lf.lfWidth,int(F.ok),F.why.c_str(),F.em,F.sx,F.sxTm,F.ascent,F.descent,F.upm,F.charset,F.cpg,GetTextAlign(dc),F.ms);fflush(logFile);}
 return dwFonts.emplace(key,std::move(F)).first->second;}
static void DwLog(bool force=false){if(!logFile)return;if(!force&&!(perf&&dwGlyphs%50==1))return;
 std::vector<float> v=dwRatios;std::sort(v.begin(),v.end());auto q=[&](double p){return v.empty()?0.f:v[std::min(v.size()-1,size_t(p*double(v.size()-1)+.5))];};
 fprintf(logFile,"dwrite glyphs=%llu replaced=%llu mismatch=%llu fallback=%llu fallback_hangul=%llu thick=%llu nofont=%llu notext=%llu multi=%llu blank=%llu align=%llu raster_fail=%llu bilevel=%llu ratio_p50=%.3f p95=%.3f max=%.3f shift00=%d shift_x_minus=%d shift_x_plus=%d shift_y_minus=%d shift_y_plus=%d ms=%.1f clip_px=%llu clip_mass_pct=%.4f\n",
  (unsigned long long)dwGlyphs,(unsigned long long)dwReplaced,(unsigned long long)dwMismatch,(unsigned long long)dwFallback,(unsigned long long)dwFallbackHangul,(unsigned long long)dwThick,(unsigned long long)dwNoFont,(unsigned long long)dwNoText,(unsigned long long)dwMulti,(unsigned long long)dwBlank,(unsigned long long)dwAlign,(unsigned long long)dwRasterFail,(unsigned long long)dwBilevel,
  q(.5),q(.95),v.empty()?0.f:v.back(),dwShift[12],dwShift[10]+dwShift[11]+dwShift[5]+dwShift[6]+dwShift[0]+dwShift[1]+dwShift[15]+dwShift[16]+dwShift[20]+dwShift[21],dwShift[13]+dwShift[14]+dwShift[8]+dwShift[9]+dwShift[3]+dwShift[4]+dwShift[18]+dwShift[19]+dwShift[23]+dwShift[24],
  dwShift[0]+dwShift[1]+dwShift[2]+dwShift[3]+dwShift[4]+dwShift[5]+dwShift[6]+dwShift[7]+dwShift[8]+dwShift[9],dwShift[15]+dwShift[16]+dwShift[17]+dwShift[18]+dwShift[19]+dwShift[20]+dwShift[21]+dwShift[22]+dwShift[23]+dwShift[24],dwMs,
  (unsigned long long)dwClipPx,dwMass?100.0*double(dwClipMass)/double(dwMass):0.0);fflush(logFile);}
// GlyphRendered(text4k.inc) 에서: g4 = DIB 의 GDI 4배 글리프(found 열부터 4w×4h). 맞으면 g4.px 를 DirectWrite 덮임으로 바꾼다.
static void DwGlyph(Glyph4&g4,int found,int code){const DwText tc=dwTake;if(!DwOn())return;LONGLONG t0=Now();dwGlyphs++;
 auto done=[&](){dwMs+=Ms(t0);DwLog();};
 if(textStyle&&*(int*)((char*)textStyle+0x24)){dwThick++;done();return;}
 if(tc.calls!=1||tc.n<1){(tc.calls?dwMulti:dwNoText)++;done();return;}
 HDC dc=*(HDC*)0x4e95dc;UINT al=GetTextAlign(dc);if(al&TA_UPDATECP){dwAlign++;done();return;}
 const DwFont&F=DwFontFor(dc);if(!F.ok){dwNoFont++;done();return;}
 // 글리프는 GDI 와 같은 길로 고른다: TextOutA = 실현된 문자 집합의 코드 페이지(보통 932) → 유니코드 → 그 글꼴의 cmap(패치 글꼴은 대역 한자 자리에 한글 모양을 둔다).
 // 한글인지는 cproto::Decode(대역 한자 → 한글 표)로만 센다(물러남 통계).
 wchar_t u[4]{};int un=MultiByteToWideChar(F.cpg,MB_ERR_INVALID_CHARS,tc.s,tc.n,u,4);if(un<=0){dwNoText++;done();return;}
 UINT32 cp=u[0];if(un>=2&&u[0]>=0xD800&&u[0]<0xDC00)cp=0x10000+((UINT32(u[0])-0xD800)<<10)+(UINT32(u[1])-0xDC00);
 cproto::ReadHangul();std::wstring ch=cproto::Decode(tc.s,tc.n);bool hangul=!ch.empty()&&ch[0]>=0xAC00&&ch[0]<=0xD7A3;
 UINT16 gi=0;if(FAILED(F.face->GetGlyphIndices(&cp,1,&gi))||!gi){dwFallback++;if(hangul)dwFallbackHangul++;
  if(logFile&&dwFallback<=20){fprintf(logFile,"dwrite fallback code=%04x cp=%04x hangul=%d\n",code,unsigned(cp),int(hangul));fflush(logFile);}done();return;}
 const int W=g4.w,H=g4.h;if(W<=0||H<=0){done();return;}
 int gdiInk=0;for(auto v:g4.px)gdiInk+=v<0x80;
 // DirectWrite 덮임(0..255)을 W×H 칸에: 펜 = TextOutA x - found, 기준선 = y + ascent (TA_BASELINE 이면 y)
 SIZE ext{};UINT ha=al&(TA_RIGHT|TA_CENTER),va=al&(TA_BASELINE|TA_BOTTOM);if(ha&&!GetTextExtentPoint32A(dc,tc.s,tc.n,&ext)){dwAlign++;done();return;}
 int px0=ha==TA_CENTER?tc.x-ext.cx/2:ha==TA_RIGHT?tc.x-ext.cx:tc.x,py0=va==TA_BASELINE?tc.y:va==TA_BOTTOM?tc.y-F.descent:tc.y+F.ascent;
 float penX=float(px0-found),baseY=float(py0);
 DWRITE_GLYPH_RUN run{};FLOAT adv=0;DWRITE_GLYPH_OFFSET off{};run.fontFace=F.face.Get();run.fontEmSize=F.em;run.glyphCount=1;run.glyphIndices=&gi;run.glyphAdvances=&adv;run.glyphOffsets=&off;
 DWRITE_MATRIX mx{F.sx,0,0,1,0,0};Microsoft::WRL::ComPtr<IDWriteGlyphRunAnalysis> ana;
 std::vector<unsigned char> cov(size_t(W)*H,0);int dwInk=0;
 if(FAILED(static_cast<IDWriteFactory2*>(fcDWFac.Get())->CreateGlyphRunAnalysis(&run,&mx,DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC,DWRITE_MEASURING_MODE_NATURAL,DWRITE_GRID_FIT_MODE_DISABLED,DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE,0.f,0.f,&ana))||!ana){dwRasterFail++;done();return;}
 RECT b{};bool three=false;ana->GetAlphaTextureBounds(DWRITE_TEXTURE_ALIASED_1x1,&b);
 if(b.right<=b.left||b.bottom<=b.top){ana->GetAlphaTextureBounds(DWRITE_TEXTURE_CLEARTYPE_3x1,&b);three=true;}
 if(b.right>b.left&&b.bottom>b.top){int tw=b.right-b.left,th=b.bottom-b.top;std::vector<unsigned char> tex(size_t(tw)*th*(three?3:1));
  if(FAILED(ana->CreateAlphaTexture(three?DWRITE_TEXTURE_CLEARTYPE_3x1:DWRITE_TEXTURE_ALIASED_1x1,&b,tex.data(),UINT32(tex.size())))){dwRasterFail++;done();return;}
  if(three)dwBilevel++;
  int ox=int(floorf(penX))+b.left,oy=int(floorf(baseY))+b.top;   // 펜·기준선은 정수(GDI 좌표)
  for(int r=0;r<th;r++){int yy=oy+r;if(yy<0||yy>=H)continue;for(int c=0;c<tw;c++){int xx=ox+c;if(xx<0||xx>=W)continue;
   int a=three?(tex[(size_t(r)*tw+c)*3]+tex[(size_t(r)*tw+c)*3+1]+tex[(size_t(r)*tw+c)*3+2])/3:tex[size_t(r)*tw+c];cov[size_t(yy)*W+xx]=(unsigned char)a;}}}
 for(auto a:cov)dwInk+=a>=128;
 if(!gdiInk&&!dwInk){dwBlank++;done();return;}   // 빈칸: 그대로
 // ±2 자리 맞춤: 불일치 / GDI 잉크
 int bestBad=INT_MAX,bdx=0,bdy=0;
 for(int dy=-2;dy<=2;dy++)for(int dx=-2;dx<=2;dx++){int bad=0;
  for(int y=0;y<H&&bad<bestBad;y++){const unsigned char*gp=g4.px.data()+size_t(y)*W;int sy=y-dy;for(int x=0;x<W;x++){int sx=x-dx;bool d=sy>=0&&sy<H&&sx>=0&&sx<W&&cov[size_t(sy)*W+sx]>=128;bad+=(gp[x]<0x80)!=d;}}
  if(bad<bestBad||(bad==bestBad&&abs(dx)+abs(dy)<abs(bdx)+abs(bdy))){bestBad=bad;bdx=dx;bdy=dy;}}
 float ratio=float(bestBad)/float(std::max(1,gdiInk));if(dwRatios.size()<200000)dwRatios.push_back(ratio);dwShift[(bdy+2)*5+(bdx+2)]++;
 if(ratio>0.25f){dwMismatch++;if(logFile&&dwMismatch<=30){fprintf(logFile,"dwrite mismatch code=%04x ratio=%.3f shift=%d,%d gdi_ink=%d dw_ink=%d size=%dx%d\n",code,ratio,bdx,bdy,gdiInk,dwInk,W,H);fflush(logFile);}done();return;}
 // 1배가 바뀌는 칸만(머리 주석): GDI 칸의 커널 ≤ 253 = 엔진의 1배 섞기가 그 화소를 바꾼다(m = 덮임+1 < 255)
 const int CW=W/4,CH=H/4;std::vector<unsigned char> keep(size_t(CW)*CH,0);
 for(int cy=0;cy<CH;cy++)for(int cx=0;cx<CW;cx++)keep[size_t(cy)*CW+cx]=Kernel(g4.px.data(),W,cx*4,cy*4)<=253;
 for(int y=0;y<H;y++){unsigned char*gp=g4.px.data()+size_t(y)*W;int sy=y-bdy;for(int x=0;x<W;x++){int sx=x-bdx;int a=sy>=0&&sy<H&&sx>=0&&sx<W?cov[size_t(sy)*W+sx]:0;
  dwMass+=unsigned(a);if(a&&!keep[size_t(y/4)*CW+x/4]){dwClipPx++;dwClipMass+=unsigned(a);a=0;}gp[x]=(unsigned char)(255-a);}}
 dwReplaced++;done();}
// 시험(RECON_PERF): WM_APP+80 op 240 = 지금까지의 통계 한 줄
static void DwTest(int op,LPARAM){if(op==240){DwLog(true);if(logFile){fprintf(logFile,"dwrite test on=%d fonts=%zu\n",int(DwOn()),dwFonts.size());fflush(logFile);}}}
