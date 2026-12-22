#include "relief/ocr_protocol.h"
#include "core/paths.h"
#include <windows.h>
#include <cstring>
#include <memory>
#include <string>

namespace sj3d {
namespace {
struct Close { void operator()(HANDLE h) const { CloseHandle(h); } };
using Handle=std::unique_ptr<void,Close>;

class WindowsReader {
    Handle memory_,ready_,done_,process_;
    OcrPacket* packet_=nullptr;
    uint32_t serial_=0;
    unsigned capacity_=0;
    bool disabled_=false;

    bool start(unsigned pixels) {
        SECURITY_ATTRIBUTES sa{sizeof sa,nullptr,TRUE};
        capacity_=pixels;
        memory_.reset(CreateFileMappingW(INVALID_HANDLE_VALUE,&sa,PAGE_READWRITE,0,
                          DWORD(sizeof(OcrPacket)+pixels),nullptr));
        ready_.reset(CreateEventW(&sa,FALSE,FALSE,nullptr));
        done_.reset(CreateEventW(&sa,FALSE,FALSE,nullptr));
        Handle parent(OpenProcess(SYNCHRONIZE,TRUE,GetCurrentProcessId()));
        if (!memory_ || !ready_ || !done_ || !parent) return false;
        packet_=static_cast<OcrPacket*>(MapViewOfFile(memory_.get(),FILE_MAP_READ|FILE_MAP_WRITE,0,0,0));
        if (!packet_) return false;
        packet_->protocol=OcrPacket::version;

        const auto exe=program_folder()/L"sj3d_ocr.exe";
        std::wstring command=L"\""+exe.wstring()+L"\"";
        HANDLE handles[]={memory_.get(),ready_.get(),done_.get(),parent.get()};
        for (auto h:handles) command+=L" "+std::to_wstring(reinterpret_cast<uintptr_t>(h));
        command+=L" "+std::to_wstring(capacity_);
        // The helper inherits only the anonymous mapping, two events and a
        // synchronisation-only reference to this process. No game handles.
        STARTUPINFOEXW si{};
        si.StartupInfo.cb=sizeof si;
        SIZE_T bytes=0;
        InitializeProcThreadAttributeList(nullptr,1,0,&bytes);
        if (!bytes) return false;
        std::vector<uint8_t> storage(bytes);
        si.lpAttributeList=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if (!InitializeProcThreadAttributeList(si.lpAttributeList,1,0,&bytes)) return false;
        PROCESS_INFORMATION pi{};
        const bool ok=UpdateProcThreadAttribute(si.lpAttributeList,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                          handles,sizeof(handles),nullptr,nullptr) &&
                      CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,TRUE,
                          CREATE_NO_WINDOW|EXTENDED_STARTUPINFO_PRESENT|BELOW_NORMAL_PRIORITY_CLASS,
                          nullptr,nullptr,&si.StartupInfo,&pi);
        DeleteProcThreadAttributeList(si.lpAttributeList);
        for (auto h:handles) SetHandleInformation(h,HANDLE_FLAG_INHERIT,0);
        if (!ok) return false;
        CloseHandle(pi.hThread);
        process_.reset(pi.hProcess);
        return true;
    }

    void close(bool idle) noexcept {
        if (process_) {
            if (idle) {
                packet_->request=0;
                SetEvent(ready_.get());
            }
            if (WaitForSingleObject(process_.get(),idle ? 150 : 0)==WAIT_TIMEOUT)
                TerminateProcess(process_.get(),5); // only our own stuck helper
            process_.reset();
        }
        if (packet_) { UnmapViewOfFile(packet_); packet_=nullptr; }
        memory_.reset(); ready_.reset(); done_.reset();
    }
    bool exchange(std::span<const uint8_t> grey,unsigned w,unsigned h,TextReading& out) {
        if (process_ && capacity_<grey.size()) close(true);
        if (!process_ && !start(unsigned(grey.size()))) return false;
        auto& p=*packet_;
        p.width=w; p.height=h;
        if (!++serial_) ++serial_;
        p.request=serial_;
        p.reply=p.available=p.count=0;
        std::memcpy(p.pixels(),grey.data(),grey.size());
        HANDLE waits[]={done_.get(),process_.get()};
        // Only this background thread waits. Leave part of the 1500 ms
        // snapshot lifetime for the local detector even if Windows hangs.
        if (!SetEvent(ready_.get()) || WaitForMultipleObjects(2,waits,FALSE,1150)!=WAIT_OBJECT_0)
            return false;
        SecureZeroMemory(p.pixels(),grey.size());
        if (!p.valid(capacity_) || p.width!=w || p.height!=h || p.reply!=serial_ ||
            p.count>kMaxTextBoxes || p.available>1 || (!p.available && p.count)) return false;
        for (unsigned i=0;i<p.count;++i) {
            const auto& b=p.boxes[i];
            if (b.left>=b.right || b.top>=b.bottom || b.right>w || b.bottom>h) return false;
        }
        out.boxes.assign(p.boxes,p.boxes+p.count);
        out.windows_boxes=p.count;
        out.windows_available=p.available!=0;
        return true;
    }
public:
    ~WindowsReader() { close(true); }
    void read(std::span<const uint8_t> grey,unsigned w,unsigned h,TextReading& out) {
        if (disabled_) return;
        try { if (exchange(grey,w,h,out)) return; }
        catch (...) { out={}; }
        // Never start a crash/relaunch loop. The fallback runs on this
        // very frame and the remainder of this worker's lifetime.
        disabled_=true;
        close(false);
    }
};
} // namespace

void read_windows_boxes(std::span<const uint8_t> grey,unsigned w,unsigned h,TextReading& out) {
    if (!w || !h || w>OcrPacket::limit || h>OcrPacket::limit || grey.size()!=size_t(w)*h) return;
    static thread_local WindowsReader reader;
    reader.read(grey,w,h,out);
}
} // namespace sj3d
