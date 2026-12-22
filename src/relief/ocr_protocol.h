#pragma once
#include "relief/text_reader.h"

namespace sj3d {

// Private anonymous mapping, one request in flight. Two auto-reset events
// transfer ownership. Only a grey guide and rectangles cross this boundary.
struct OcrPacket {
    static constexpr uint32_t version=0x53594f01;
    static constexpr unsigned limit=4096;
    uint32_t protocol,request,reply,width,height,available,count;
    TextBox boxes[kMaxTextBoxes];
    uint8_t* pixels() { return reinterpret_cast<uint8_t*>(this+1); }
    bool valid(unsigned capacity) const {
        return protocol==version && width && height && width<=limit &&
               height<=limit && width*height<=capacity;
    }
};

// The local detector also splits long rows in exactly the same way.
void append_text_box(TextReading& out,TextBox box,unsigned w,unsigned h,bool fragments=false);
void read_windows_boxes(std::span<const uint8_t> grey,unsigned w,unsigned h,TextReading& out);
} // namespace sj3d
