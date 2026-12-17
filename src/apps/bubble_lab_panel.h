#pragma once
#include "bridge/surface_channel.h"
#include <mutex>
#include <thread>
#include <windowsx.h>

namespace sj3d {
// UI and GDI live entirely off the presentation thread. The latter never
// waits for the UI, including while a slider is dragged or a window moves.
class BubblePanel {
    using C=BubbleConfig;
    struct Feedback {
        BubbleReading lab{};
        uint64_t picture=0,when=0;
        bool flat=true;
        unsigned usable=0;
    };
    static constexpr int width=460,height=524;
    std::mutex guard_;
    C pending_{1,1},requested_{1,1};
    Feedback shared_{};
    uint32_t echoed_=0,announced_=0;
    LabSender sender_;
    // Everything below except the thread handle belongs to the UI.
    C edit_{1,1};
    Feedback frame_{};
    int row_=0,zone_=-1;
    unsigned keys_=0;
    bool dragging_=false;
    std::jthread ui_;
    void commit() {
        ++edit_.revision;
        std::lock_guard lock(guard_);
        pending_=edit_;
    }
    void toggle() { edit_.bank^=1;commit(); }
    int low() const { return row_==C::Count?-20:C::minimum[row_]; }
    int high() const { return row_==C::Count?20:C::maximum[row_]; }
    int& value() { return row_==C::Count ? edit_.bias[zone_] : edit_.value[row_]; }
    void adjust(int v) {
        v=std::clamp(v,low(),high());
        if(edit_.bank && value()==v)return;
        value()=v;edit_.bank=1;commit();
    }
    void slide(int x) { adjust(low()+((high()-low())*std::clamp(x-163,0,221)+110)/221); }
    void click(HWND w,int x,int y) {
        if(y<48) {
            if(x<264) {
                edit_.bank=x<139?0:1;
                commit();
            } else if(x>318) {
                const auto rev=edit_.revision;
                edit_={rev,1};
                commit();
            }
        } else if(y>=61 && y<285) {
            row_=(y-61)/28;
            if(row_==C::Count && zone_<0)zone_=0;
            if(x>=153) {
                SetCapture(w);dragging_=true;slide(x);
            }
        } else if(x>=16 && x<272 && y>=308 && y<452) {
            zone_=(x-16)/64+4*((y-308)/48);
            row_=C::Count;
        }
    }
    void key(HWND w,int k) {
        switch(k) {
        case 'J': case VK_ESCAPE:
            ShowWindow(w,k==VK_ESCAPE || IsWindowVisible(w)?SW_HIDE:SW_SHOWNOACTIVATE);break;
        case 'B': toggle();break;
        case VK_TAB: case 'K': case VK_DOWN:
            row_=(row_+1)%(zone_<0?7:8);break;
        case VK_UP: row_=(row_+(zone_<0?6:7))%(zone_<0?7:8);break;
        case 'U': case VK_LEFT: adjust(value()-1);break;
        case 'I': case VK_RIGHT: adjust(value()+1);break;
        }
    }
    void paint(HWND w) {
        PAINTSTRUCT ps{};
        auto dest=BeginPaint(w,&ps);
        auto dc=CreateCompatibleDC(dest);
        auto bmp=CreateCompatibleBitmap(dest,width,height);
        auto old=SelectObject(dc,bmp);
        auto font=SelectObject(dc,GetStockObject(DEFAULT_GUI_FONT));
        SetBkMode(dc,TRANSPARENT);
        const auto box=[&](int x,int y,int dx,int dy,COLORREF color) {
            RECT r{x,y,x+dx,y+dy};
            SetDCBrushColor(dc,color);
            FillRect(dc,&r,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        };
        constexpr auto fg=RGB(230,239,244),muted=RGB(159,180,201),green=RGB(86,231,189),
                       bg=RGB(14,22,32),line=RGB(42,59,76),amber=RGB(255,195,94);
        const auto label=[&](int x,int y,const wchar_t* s,COLORREF color) {
            SetTextColor(dc,color);TextOutW(dc,x,y,s,lstrlenW(s));
        };
        box(0,0,width,height,bg);
        box(16,12,119,32,edit_.bank?line:green);
        box(140,12,119,32,edit_.bank?green:line);
        box(321,12,123,32,line);
        label(34,21,L"A   Référence",edit_.bank?fg:bg);
        label(158,21,L"B   Laboratoire",edit_.bank?bg:fg);
        label(335,21,L"Réinitialiser B",fg);
        wchar_t text[100]{};
        static constexpr const wchar_t* names[]={L"Inertie (ms)",L"Partage (%)",L"Fusion (‰)",
            L"Séparation (‰)",L"Autonomie (%)",L"Actualisation (%)",L"Puissance (%)"};
        for(int i=0;i<8;++i) {
            const int y=61+i*28;
            const bool local=i==7;
            const int a=local?-20:C::minimum[i],b=local?20:C::maximum[i];
            const int v=local?(zone_<0?0:edit_.bias[zone_]):edit_.value[i];
            if(row_==i)box(8,y,444,26,RGB(28,48,63));
            if(local) {
                if(zone_<0)wcscpy_s(text,L"Choisir une zone");
                else swprintf_s(text,L"Seuil zone %d (pts)",zone_+1);
            }
            label(16,y+6,local?text:names[i],row_==i?green:fg);
            if(local && zone_<0)continue;
            const int x=(v-a)*221/(b-a);
            box(163,y+12,221,3,line);box(163,y+12,x,3,green);
            box(160+x,y+7,7,13,edit_.bank?green:muted);
            swprintf_s(text,L"%d",v);label(408,y+6,text,fg);
        }
        const auto& d=frame_.lab;
        const bool current=frame_.when && GetTickCount64()-frame_.when<=800;
        const bool applied=current && d.config==edit_;
        label(16,288,L"Confiance locale   ·   cliquer pour régler une zone",muted);
        for(int y=0;y<18;++y)for(int x=0;x<32;++x) {
            const int k=x/8+4*(y/6);
            const int m=current?d.cells[x+32*y]:0;
            box(16+8*x,308+8*y,7,7,m&128?green:m?RGB(35,65+m,110+m):line);
            if(zone_==k && (x%8==0 || y%6==0 || x%8==7 || y%6==5))
                box(16+8*x,308+8*y,3,3,amber);
        }
        label(288,308,!current?L"Signal en attente":!applied?L"Réglage en attente":
            edit_.bank?L"B confirmé":L"A confirmé",applied?green:amber);
        if(current) {
            swprintf_s(text,L"Original %llu",frame_.picture);label(288,328,text,fg);
            label(288,347,frame_.flat?L"Image à plat":L"Paire stéréo",frame_.flat?amber:fg);
            swprintf_s(text,L"%u plans utilisables",frame_.usable);label(288,366,text,muted);
            swprintf_s(text,L"%u mesures",d.observed);label(288,386,text,muted);
            swprintf_s(text,L"%u actualisations",d.refreshed);label(288,405,text,green);
            swprintf_s(text,L"dont %u aidées",d.helped);label(288,424,text,green);
        }
        label(16,462,L"Ctrl + Alt   ·   J afficher / masquer    B comparer    K ligne suivante",fg);
        label(16,482,L"U / I diminuer / augmenter    ·    Un réglage réactive B",fg);
        label(16,502,keys_==31?L"Bleu  mesure    Vert  seuil atteint    Jaune  zone sélectionnée":
            L"Raccourci occupé. Utiliser les boutons ou les flèches.",keys_==31?muted:amber);
        BitBlt(dest,0,0,width,height,dc,0,0,SRCCOPY);
        SelectObject(dc,font);SelectObject(dc,old);DeleteObject(bmp);DeleteDC(dc);
        EndPaint(w,&ps);
    }
    static LRESULT CALLBACK proc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
        if(msg==WM_NCCREATE)SetWindowLongPtrW(w,GWLP_USERDATA,
            LONG_PTR(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
        auto* p=reinterpret_cast<BubblePanel*>(GetWindowLongPtrW(w,GWLP_USERDATA));
        if(!p)return DefWindowProcW(w,msg,wp,lp);
        switch(msg) {
        case WM_CLOSE: ShowWindow(w,SW_HIDE);return 0;
        case WM_TIMER:
            if(!IsWindowVisible(w))return 0;
            { std::lock_guard lock(p->guard_);p->frame_=p->shared_; }
            break;
        case WM_HOTKEY: case WM_KEYDOWN: p->key(w,int(wp));break;
        case WM_LBUTTONDOWN: p->click(w,GET_X_LPARAM(lp),GET_Y_LPARAM(lp));break;
        case WM_MOUSEMOVE:
            if(!p->dragging_)return 0;
            p->slide(GET_X_LPARAM(lp));break;
        case WM_LBUTTONUP: if(p->dragging_)ReleaseCapture();break;
        case WM_CAPTURECHANGED: p->dragging_=false;break;
        case WM_PAINT: p->paint(w);return 0;
        default: return DefWindowProcW(w,msg,wp,lp);
        }
        InvalidateRect(w,nullptr,FALSE);return 0;
    }
    void run(std::stop_token stop) {
        const auto instance=GetModuleHandleW(nullptr);
        WNDCLASSW cls{};
        cls.lpfnWndProc=proc;cls.hInstance=instance;
        cls.lpszClassName=L"SyPlay3D.BubbleLab";
        cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        if(!RegisterClassW(&cls))return;
        constexpr DWORD style=WS_CAPTION|WS_SYSMENU|WS_POPUP;
        RECT rect{0,0,width,height};
        AdjustWindowRectEx(&rect,style,FALSE,WS_EX_TOPMOST);
        auto w=CreateWindowExW(WS_EX_TOPMOST,cls.lpszClassName,L"SyPlay3D   ·   Laboratoire du relief",
            style,24,36,rect.right-rect.left,rect.bottom-rect.top,nullptr,nullptr,instance,this);
        if(w) {
            unsigned bit=1;
            for(int k:{'J','B','K','U','I'}) {
                if(RegisterHotKey(w,k,MOD_CONTROL|MOD_ALT|(k=='U'||k=='I'?0:MOD_NOREPEAT),k))keys_|=bit;
                bit<<=1;
            }
            if(!(keys_&1))ShowWindow(w,SW_SHOWNOACTIVATE);
            SetTimer(w,1,100,nullptr);
            MSG m;
            while(!stop.stop_requested() && IsWindow(w)) {
                MsgWaitForMultipleObjects(0,nullptr,FALSE,100,QS_ALLINPUT);
                while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)) {
                    TranslateMessage(&m);
                    DispatchMessageW(&m);
                }
            }
            for(int k:{'J','B','K','U','I'})UnregisterHotKey(w,k);
            DestroyWindow(w);
        }
        UnregisterClassW(cls.lpszClassName,instance);
    }
public:
    BubblePanel():ui_([this](std::stop_token stop){run(stop);}) {}
    void disconnect() { sender_.close();echoed_=announced_=0; }
    template<class Log>
    void tick(LONG64 id,uint32_t generation,const SurfaceHints* hints,bool flat,Log log) {
        const auto now=GetTickCount64();
        {
            std::unique_lock lock(guard_,std::try_to_lock);
            if(lock) {
                requested_=pending_;
                if(hints)shared_={hints->lab,hints->tag.picture,now,flat,hints->tag.usable};
            }
        }
        sender_.send(id,generation,requested_,now);
        const auto report=[&](const char* action,const C& c,uint64_t pic) {
            const auto& v=c.value;
            const auto& b=c.bias;
            log("Bubble lab: %s rev %u bank %c original %llu inertia %d sharing %d fusion %d split %d "
                "autonomy %d refresh %d power %d bias %d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d",
                action,c.revision,c.bank?'B':'A',pic,v[0],v[1],v[2],v[3],v[4],v[5],v[6],
                b[0],b[1],b[2],b[3],b[4],b[5],b[6],b[7],b[8],b[9],b[10],b[11]);
        };
        if(announced_!=requested_.revision) {
            report("request",requested_,0);announced_=requested_.revision;
        }
        if(!hints)return;
        const auto& d=hints->lab;
        if(echoed_!=d.config.revision) {
            report("sensor",d.config,hints->tag.picture);echoed_=d.config.revision;
        }
        if(d.config.enabled() && (d.proposals || !(hints->tag.picture%16)))
            log("Bubble field: original %llu rev %u flat %u observed %u refreshed %u helped %u private %03x",
                hints->tag.picture,d.config.revision,unsigned(flat),d.observed,d.refreshed,d.helped,d.proposals);
    }
};
} // namespace sj3d
