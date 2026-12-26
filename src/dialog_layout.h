#pragma once
#include <windows.h>
#include <algorithm>
#include <string>

namespace indicator::dialog_layout {
inline RECT Units(HWND dialog,int x,int y,int width,int height){
    RECT rectangle{x,y,x+width,y+height};MapDialogRect(dialog,&rectangle);return rectangle;
}
inline void Place(HWND dialog,int id,int x,int y,int width,int height){
    const auto rectangle=Units(dialog,x,y,width,height);
    SetWindowPos(GetDlgItem(dialog,id),nullptr,rectangle.left,rectangle.top,rectangle.right-rectangle.left,rectangle.bottom-rectangle.top,SWP_NOZORDER|SWP_NOACTIVATE);
}
inline std::wstring Caption(HWND control){
    std::wstring value(GetWindowTextLengthW(control)+1,L'\0');
    value.resize(GetWindowTextW(control,value.data(),static_cast<int>(value.size())));return value;
}
inline RECT Measure(HWND control,const std::wstring& text,int width=0){
    auto dc=GetDC(control);auto font=reinterpret_cast<HFONT>(SendMessageW(control,WM_GETFONT,0,0));
    auto previous=font?SelectObject(dc,font):nullptr;
    RECT rectangle{0,0,width,0};
    DrawTextW(dc,text.c_str(),static_cast<int>(text.size()),&rectangle,DT_CALCRECT|DT_NOPREFIX|(width?DT_WORDBREAK:DT_SINGLELINE));
    if(!width){SIZE extent{};GetTextExtentPoint32W(dc,text.c_str(),static_cast<int>(text.size()),&extent);rectangle.right=std::max(rectangle.right,extent.cx);rectangle.bottom=std::max(rectangle.bottom,extent.cy);}
    if(previous)SelectObject(dc,previous);ReleaseDC(control,dc);return rectangle;
}
inline int TextWidth(HWND dialog,HWND control,const std::wstring& text){
    const auto base=Units(dialog,0,0,4,8);const auto measured=Measure(control,text);
    return (measured.right*4+base.right-1)/base.right;
}
inline int TextWidth(HWND dialog,int id){
    auto control=GetDlgItem(dialog,id);return TextWidth(dialog,control,Caption(control));
}
inline int TextHeight(HWND dialog,int id,int width){
    auto control=GetDlgItem(dialog,id);const auto base=Units(dialog,0,0,4,8);
    const auto measured=Measure(control,Caption(control),Units(dialog,0,0,width,0).right);
    return std::max(12,static_cast<int>((measured.bottom*8+base.bottom-1)/base.bottom));
}
inline void Resize(HWND dialog, int width, int height, bool bottomRight = false) {
    RECT client{}, window{};
    GetClientRect(dialog, &client);
    GetWindowRect(dialog, &window);
    const auto size = Units(dialog, 0, 0, width, height);
    const int outerWidth = size.right + window.right - window.left - client.right;
    const int outerHeight = size.bottom + window.bottom - window.top - client.bottom;
    int x = window.left, y = window.top;
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    HMONITOR hMon = bottomRight
        ? MonitorFromPoint([] { POINT p{}; GetCursorPos(&p); return p; }(), MONITOR_DEFAULTTOPRIMARY)
        : MonitorFromWindow(dialog, MONITOR_DEFAULTTONEAREST);
    if (GetMonitorInfoW(hMon, &monitor)) {
        if (bottomRight) {
            const int margin = MulDiv(10, static_cast<int>(GetDpiForWindow(dialog) ? GetDpiForWindow(dialog) : 96), 96);
            x = monitor.rcWork.right - outerWidth - margin;
            y = monitor.rcWork.bottom - outerHeight - margin;
        }
        x = std::max(monitor.rcWork.left, std::min<LONG>(x, monitor.rcWork.right - outerWidth));
        y = std::max(monitor.rcWork.top, std::min<LONG>(y, monitor.rcWork.bottom - outerHeight));
    }
    SetWindowPos(dialog, nullptr, x, y, outerWidth, outerHeight, SWP_NOZORDER | SWP_NOACTIVATE);
    if (IsWindowVisible(dialog)) {
        RedrawWindow(dialog, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    }
}
}
