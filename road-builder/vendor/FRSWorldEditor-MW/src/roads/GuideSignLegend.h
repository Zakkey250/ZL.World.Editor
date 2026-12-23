#pragma once
#include <windows.h>
#include <string>
#include <vector>

namespace roads {
struct LegendSpan { int x,y,end; };
struct SignLegend { int width=96,height=32; std::vector<LegendSpan> ink; };

// Bake the wording into the same mesh as the board. The lettering travels with
// the road asset and needs neither a font nor a new material in the game.
inline SignLegend MakeSignLegend(const std::string& label,const std::string& number,int badge) {
    SignLegend result;
    HDC dc=CreateCompatibleDC(nullptr);
    if(!dc)return result;
    auto wide=[](const std::string& s) {
        int size=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),int(s.size()),nullptr,0);
        std::wstring w(size,L' ');if(size)MultiByteToWideChar(CP_UTF8,0,s.data(),int(s.size()),w.data(),size);
        return w;
    };
    auto title=wide(label),route=wide(number);
    HFONT font=CreateFontW(-21,0,0,0,FW_BOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,NONANTIALIASED_QUALITY,DEFAULT_PITCH,L"Meiryo");
    auto oldFont=SelectObject(dc,font);
    SIZE size{};GetTextExtentPoint32W(dc,title.data(),int(title.size()),&size);
    const int left=badge && !route.empty() ? 50 : 5;
    result.width=std::clamp(int(size.cx)+left+6,64,350);
    BITMAPINFO info{};info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);info.bmiHeader.biWidth=result.width;
    info.bmiHeader.biHeight=-result.height;info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;
    void* bits=nullptr;auto bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    if(bitmap && bits) {
        auto oldBitmap=SelectObject(dc,bitmap);
        const RECT board{0,0,result.width,result.height};FillRect(dc,&board,(HBRUSH)GetStockObject(BLACK_BRUSH));
        SetTextColor(dc,RGB(255,255,255));SetBkMode(dc,TRANSPARENT);
        RECT text{left,0,result.width-3,result.height};
        DrawTextW(dc,title.data(),int(title.size()),&text,DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
        if(left==50) {
            auto oldBrush=SelectObject(dc,GetStockObject(HOLLOW_BRUSH));
            auto oldPen=SelectObject(dc,GetStockObject(WHITE_PEN));
            if(badge==1) {
                POINT shield[]={{3,4},{44,4},{43,20},{36,25},{24,30},{11,25},{4,20}};
                Polygon(dc,shield,int(std::size(shield)));
            } else RoundRect(dc,3,3,45,29,5,5);
            auto digits=CreateFontW(-15,0,0,0,FW_BOLD,0,0,0,DEFAULT_CHARSET,0,0,NONANTIALIASED_QUALITY,0,L"Meiryo");
            SelectObject(dc,digits);RECT box{4,3,43,25};DrawTextW(dc,route.data(),int(route.size()),&box,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
            SelectObject(dc,font);DeleteObject(digits);SelectObject(dc,oldPen);SelectObject(dc,oldBrush);
        }
        GdiFlush();
        auto pixels=static_cast<const DWORD*>(bits);
        for(int y=0;y<result.height;++y)for(int x=0;x<result.width;) {
            if(!(pixels[y*result.width+x]&0xffffff)){++x;continue;}
            int start=x++;while(x<result.width && (pixels[y*result.width+x]&0xffffff))++x;
            result.ink.push_back({start,y,x});
        }
        SelectObject(dc,oldBitmap);
    }
    if(bitmap)DeleteObject(bitmap);
    SelectObject(dc,oldFont);if(font)DeleteObject(font);DeleteDC(dc);
    return result;
}
}
