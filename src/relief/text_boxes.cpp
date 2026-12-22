#include "relief/ocr_protocol.h"
#include <algorithm>

namespace sj3d {
// Long lines are split so that a moving word cannot borrow the evidence of
// a fixed one at the other end. Bound work even on dense menus.
void append_text_box(TextReading& out,TextBox b,unsigned w,unsigned h,bool fragments) {
    if (b.left>=b.right || b.top>=b.bottom || b.right>w || b.bottom>h) return;
    const unsigned height=b.bottom-b.top;
    if (height<6 || height>96 || b.right-b.left<8) return;
    const unsigned pad=std::clamp(height/6,2u,5u);
    // A row of connected strokes can miss a partially transparent first
    // or last glyph. Search just beyond it. Only matched ink is protected.
    const unsigned margin=fragments ? std::min(40u,height*3/2) : pad;
    b.left-=std::min(margin,b.left);
    b.top-=std::min(pad,b.top);
    b.right=std::min(w,b.right+margin);
    b.bottom=std::min(h,b.bottom+pad);
    const unsigned limit=std::clamp(14u*height,96u,320u);
    const unsigned count=(b.right-b.left+limit-1)/limit;
    for (unsigned i=0;i<count && out.boxes.size()<kMaxTextBoxes;++i) {
        TextBox box{b.left+(b.right-b.left)*i/count,b.top,
                    b.left+(b.right-b.left)*(i+1)/count,b.bottom};
        bool covered=false;
        for (const auto& a:out.boxes) {
            const auto x=std::max(a.left,box.left), y=std::max(a.top,box.top);
            const auto r=std::min(a.right,box.right), d=std::min(a.bottom,box.bottom);
            if (r>x && d>y && (r-x)*(d-y)*4>=(box.right-box.left)*(box.bottom-box.top)*3) {
                covered=true;
                break;
            }
        }
        if (!covered) out.boxes.push_back(box);
    }
}
} // namespace sj3d
