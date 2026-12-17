#pragma once
#include "core/depth_signals.h"
#include <algorithm>
#include <cstring>
#include <cstdlib>
#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace sj3d {
// A column is a stack of constant RGB spans. A nonzero vertical jump at
// (x,y) starts a new span, taking its exact colour from the input.
// Horizontal jumps locate the sides. Dense 8-bit jumps avoid worst-case
// run-list expansion on grainy images, and allow constant-time lookup.
struct ColourColumns {
    static constexpr int width=kSignalWidth,height=kSignalHeight;
    uint8_t vertical[width*height],horizontal[width*height];

    explicit ColourColumns(const SignalGrid& g) {
#if defined(_M_X64) || defined(__SSE2__)
        static_assert(width%4==0 && sizeof(SignalPixel)==8);
        const auto load=[](const SignalPixel* p) {
            const auto lo=_mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
            const auto hi=_mm_loadu_si128(reinterpret_cast<const __m128i*>(p+2));
            return _mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps(lo),_mm_castsi128_ps(hi),
                                                    _MM_SHUFFLE(2,0,2,0)));
        };
        const auto write=[](uint8_t* out,__m128i a,__m128i b) {
            // Four independent max(|dR|,|dG|,|dB|) in parallel. The high
            // byte is an interface tag and is never part of contrast.
            const auto d=_mm_sub_epi8(_mm_max_epu8(a,b),_mm_min_epu8(a,b));
            const auto v=_mm_max_epu8(d,_mm_max_epu8(_mm_srli_epi32(d,8),_mm_srli_epi32(d,16)));
            const auto lanes=_mm_and_si128(v,_mm_set1_epi32(255));
            const auto pairs=_mm_packs_epi32(lanes,lanes);
            const int bytes=_mm_cvtsi128_si32(_mm_packus_epi16(pairs,pairs));
            std::memcpy(out,&bytes,4);
        };
        __m128i row[width/4];
        for(int y=0;y<height;++y) {
            auto last=_mm_setzero_si128();
            for(int x=0;x<width;x+=4) {
                const int i=y*width+x;
                const auto c=load(g.data()+i);
                const auto left=_mm_or_si128(_mm_slli_si128(c,4),_mm_srli_si128(last,12));
                write(horizontal+i,c,left);
                write(vertical+i,c,y?row[x/4]:c);
                row[x/4]=last=c;
            }
            horizontal[y*width]=0;
        }
#else
        for(int i=0;i<height*width;i++) {
            const auto jump=[&](int j) {
                int value=0;
                for(int b:{0,8,16})value=std::max(value,std::abs(int(g[i].rgb>>b&255)-int(g[j].rgb>>b&255)));
                return uint8_t(value);
            };
            vertical[i]=i>=width?jump(i-width):0;
            horizontal[i]=i%width?jump(i-1):0;
        }
#endif
    }

    int jump(int i,int step) const {
        return step==1 ? horizontal[i+1] : vertical[step>0 ? i+width : i];
    }
    // Positions refer to raw colour, including when Z is vertically flipped.
    template<class Emit> void spans(const SignalGrid& g,int x,Emit emit) const {
        int start=0;
        for(int y=1;y<height;++y) {
            const int i=y*width+x;
            if(vertical[i] || ((g[i].rgb^g[i-width].rgb)>>24)) {
                emit(start,y,g[start*width+x].rgb);
                start=y;
            }
        }
        emit(start,height,g[start*width+x].rgb);
    }
};
} // namespace sj3d
