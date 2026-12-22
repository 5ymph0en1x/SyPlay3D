// Private companion of the portable engine. No D3D, disk captures, text
// transcription, named IPC objects or network access.
#include "relief/ocr_protocol.h"
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>

namespace {
using namespace sj3d;
using namespace winrt::Windows;
using Media::Ocr::OcrEngine;
using namespace Graphics::Imaging;

void recognise(const OcrEngine& engine,std::span<const uint8_t> grey,unsigned w,unsigned h,TextReading& out) {
    Storage::Streams::DataWriter writer;
    writer.WriteBytes(winrt::array_view<const uint8_t>(grey.data(),grey.data()+grey.size()));
    auto bitmap=SoftwareBitmap::CreateCopyFromBuffer(writer.DetachBuffer(),BitmapPixelFormat::Gray8,
                                                    int(w),int(h),BitmapAlphaMode::Ignore);
    const auto request=engine.RecognizeAsync(bitmap);
    // Keep time for the built-in detector before the snapshot expires.
    if (request.wait_for(std::chrono::milliseconds(900))!=Foundation::AsyncStatus::Completed) {
        request.Cancel();
        return;
    }
    const auto result=request.GetResults();
    out.windows_available=true;
    for (const auto& line:result.Lines()) {
        TextBox row{};
        for (const auto& word:line.Words()) {
            const auto r=word.BoundingRect();
            if (!(r.X>=0 && r.Y>=0 && r.Width>0 && r.Height>0 &&
                  r.X+r.Width<=float(w)+1 && r.Y+r.Height<=float(h)+1)) continue;
            const TextBox next{unsigned(r.X),unsigned(r.Y),
                std::min(w,unsigned(std::ceil(r.X+r.Width))),std::min(h,unsigned(std::ceil(r.Y+r.Height)))};
            if (row.right && (next.left>row.right+2*(row.bottom-row.top) ||
                              next.right+2*(row.bottom-row.top)<row.left)) {
                append_text_box(out,row,w,h);
                row={};
            }
            if (!row.right) row=next;
            else row={std::min(row.left,next.left),std::min(row.top,next.top),
                      std::max(row.right,next.right),std::max(row.bottom,next.bottom)};
        }
        if (row.right) append_text_box(out,row,w,h);
        if (out.boxes.size()==kMaxTextBoxes) break;
    }
    out.windows_boxes=unsigned(out.boxes.size());
}

struct Apartment {
    Apartment() { winrt::init_apartment(winrt::apartment_type::multi_threaded); }
    ~Apartment() { winrt::clear_factory_cache(); winrt::uninit_apartment(); }
};

int serve(OcrPacket& packet,unsigned capacity,HANDLE parent,HANDLE ready,HANDLE done) {
    // All activation factories, the recogniser and its asynchronous results
    // live inside one MTA lifetime. Never uninitialise between frames.
    Apartment apartment;
    const unsigned limit=OcrEngine::MaxImageDimension();
    auto engine=OcrEngine::TryCreateFromUserProfileLanguages();
    if (!engine) {
        const auto languages=OcrEngine::AvailableRecognizerLanguages();
        if (languages.Size()) engine=OcrEngine::TryCreateFromLanguage(languages.GetAt(0));
    }
    if (!engine) return 2;
    HANDLE waits[]={parent,ready};
    for (;;) {
        const DWORD event=WaitForMultipleObjects(2,waits,FALSE,INFINITE);
        if (event==WAIT_OBJECT_0) return 0;
        if (event!=WAIT_OBJECT_0+1 || !packet.valid(capacity)) return 3;
        const auto request=packet.request,w=packet.width,h=packet.height;
        if (!request) return 0;
        TextReading result;
        if (std::max(w,h)<=limit)
            recognise(engine,{packet.pixels(),size_t(w)*h},w,h,result);
        packet.available=result.windows_available;
        packet.count=unsigned(result.boxes.size());
        std::copy(result.boxes.begin(),result.boxes.end(),packet.boxes);
        packet.reply=request;
        if (!SetEvent(done)) return 4;
    }
}
} // namespace

int wmain(int argc,wchar_t** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX);
    if (argc!=6) return 1;
    const auto handle=[&](int i){return reinterpret_cast<HANDLE>(std::wcstoull(argv[i],nullptr,10));};
    const auto capacity=std::wcstoul(argv[5],nullptr,10);
    if (!capacity || capacity>sj3d::OcrPacket::limit*sj3d::OcrPacket::limit) return 1;
    auto* p=static_cast<sj3d::OcrPacket*>(MapViewOfFile(handle(1),FILE_MAP_READ|FILE_MAP_WRITE,
                                                       0,0,sizeof(sj3d::OcrPacket)+capacity));
    if (!p) return 1;
    int rc=2;
    try { rc=serve(*p,capacity,handle(4),handle(2),handle(3)); }
    catch (...) {} // No recogniser or unavailable API. Parent uses its local detector.
    UnmapViewOfFile(p);
    return rc;
}
