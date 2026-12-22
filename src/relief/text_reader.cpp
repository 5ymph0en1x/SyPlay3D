#include "relief/ocr_protocol.h"
#include <algorithm>
#include <cmath>

namespace sj3d {
namespace {
// Language-independent fallback. Find narrow strokes of either polarity,
// group connected strokes into glyphs, then look for several glyphs of
// similar height on a common baseline. No rectangle directly masks pixels.
void find_rows(std::span<const uint8_t> image,unsigned w,unsigned h,TextReading& out) {
    // At low resolutions bold vertical stems can still span four pixels.
    const unsigned r=std::clamp((h+144)/288,5u,8u);
    std::vector<uint8_t> marks(image.size());
    for (unsigned y=r;y+r<h;++y) for (unsigned x=r;x+r<w;++x) {
        const unsigned p=y*w+x;
        const int c=image[p], l=image[p-r], a=image[p+r], u=image[p-r*w], b=image[p+r*w];
        const int bright=std::min(std::max(l,a),std::max(u,b));
        const int dark=std::max(std::min(l,a),std::min(u,b));
        marks[p]=c>=bright+32 ? 1 : c<=dark-32 ? 2 : 0;
    }
    struct Glyph { TextBox box; uint8_t polarity; };
    std::vector<Glyph> glyphs;
    std::vector<unsigned> pending;
    // The unmarked rim keeps every neighbour in range, even at odd sizes.
    for (unsigned start=0;start<marks.size();++start) {
        const auto sign=marks[start];
        if (!sign) continue;
        marks[start]=0;
        pending.push_back(start);
        unsigned l=w,t=h,right=0,bottom=0,n=0;
        while (!pending.empty()) {
            const auto p=pending.back();
            pending.pop_back();
            const unsigned x=p%w,y=p/w;
            l=std::min(l,x); right=std::max(right,x+1);
            t=std::min(t,y); bottom=std::max(bottom,y+1);
            ++n;
            for (unsigned j=p-w;j<=p+w;j+=w) for (unsigned k=j-1;k<=j+1;++k)
                // Compare with the seed, not the last neighbour. This stops
                // a run from drifting into similarly shaped foliage or stone.
                if (marks[k]==sign && std::abs(int(image[start])-int(image[k]))<=26) {
                    marks[k]=0;
                    pending.push_back(k);
                }
        }
        const unsigned height=bottom-t,width=right-l;
        if (height<6 || height>72 || width<2 || width>height*2 ||
            n*9<height*width || n*10>9*height*width) continue;
        glyphs.push_back({{l,t,right,bottom},sign});
        if (glyphs.size()>=16000) break;
    }
    std::sort(glyphs.begin(),glyphs.end(),[](auto a,auto b){
        if (a.box.left!=b.box.left) return a.box.left<b.box.left;
        return a.box.right>b.box.right; // favour full glyphs over fragments
    });
    struct Line { TextBox box; unsigned height,baseline,count; uint8_t sign; };
    std::vector<Line> lines;
    for (const auto& g:glyphs) {
        const auto& b=g.box;
        const unsigned height=b.bottom-b.top;
        Line* best=nullptr;
        int cost=1000;
        for (auto& row:lines) {
            if (g.polarity!=row.sign || b.left+1<row.box.right ||
                b.left>row.box.right+row.height || 2*height<row.height || height>row.height*2) continue;
            const int d=std::abs(int(b.bottom)-int(row.baseline));
            const int score=2*d+int(b.left)-int(row.box.right);
            if (d<=int(row.height/4+1) && score<cost) { best=&row; cost=score; }
        }
        if (best) {
            best->box.right=b.right;
            best->box.top=std::min(best->box.top,b.top);
            best->box.bottom=std::max(best->box.bottom,b.bottom);
            ++best->count;
        } else lines.push_back({b,height,b.bottom,1,g.polarity});
        if (lines.size()>512) {
            for (const auto& row:lines) if (row.box.right+row.height<b.left && row.count>=5)
                append_text_box(out,row.box,w,h,true);
            std::erase_if(lines,[&](const Line& row){return row.box.right+row.height<b.left;});
        }
        if (out.boxes.size()==kMaxTextBoxes) return;
    }
    for (const auto& row:lines) if (row.count>=5) append_text_box(out,row.box,w,h,true);
}
} // namespace

TextReading read_text(std::span<const uint8_t> grey,unsigned width,unsigned height,bool try_windows) {
    TextReading result;
    if (!width || !height || width>4096 || height>4096 || grey.size()!=size_t(width)*height) return result;
    if (try_windows) {
        try { read_windows_boxes(grey,width,height,result); }
        catch (...) { result={}; }
    }
    if (result.boxes.size()<kMaxTextBoxes) find_rows(grey,width,height,result);
    return result;
}
} // namespace sj3d
