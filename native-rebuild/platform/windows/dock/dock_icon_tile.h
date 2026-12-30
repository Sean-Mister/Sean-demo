#pragma once
#include "platform/windows/widget_ui/widget_canvas.h"
#include <algorithm>
#include <cmath>

namespace lume::platform::windows {
// Match the inset and corner profile of Lume's built-in 256px Dock controls.
// All measurements use the visible face, not the source ICO's transparent canvas.
inline constexpr float DockTileInset = .03125f;
inline constexpr float DockTileRadius = .24f;
inline WidgetRect DockTileFace(WidgetRect r) {
    const auto d = r.width * DockTileInset;
    return {r.x + d, r.y + d, r.width - 2*d, r.height - 2*d};
}

// Input and output are premultiplied BGRA. The caller caches each result once
// per source image so changes in hover scale do not resample a new tile.
inline WidgetBitmap MakeDockIconTile(const WidgetBitmap& icon) {
    if (!icon.width || !icon.height || icon.width > 256 || icon.height > 256 ||
        icon.pixels.size() != static_cast<std::size_t>(icon.width)*icon.height) return {};
    const int w = static_cast<int>(icon.width), h = static_cast<int>(icon.height);
    auto pixel = [&](int x, int y) {
        return icon.pixels[std::clamp(y,0,h-1)*w + std::clamp(x,0,w-1)];
    };
    int left=w, top=h, right=-1, bottom=-1;
    unsigned peakAlpha=0;
    for (int y=0; y<h; ++y) for (int x=0; x<w; ++x) {
        const auto p=pixel(x,y);
        const auto a=p>>24;
        if (a < 80) continue; // ignore the Windows drop shadow
        left=std::min(left,x); right=std::max(right,x);
        top=std::min(top,y); bottom=std::max(bottom,y);
        peakAlpha=std::max(peakAlpha,a);
    }
    if (!peakAlpha) return {};
    const int width=right-left+1, height=bottom-top+1;
    // A supplied square tile (including the native controls) already contains
    // its own padding and backdrop. Fit it to the mask instead of nesting it.
    int covered=0;
    const auto opaque=[&](float u,float v){
        return (pixel(left+int(u*width),top+int(v*height))>>24)>210;
    };
    for (float t : {.19f,.81f}) {
        covered += opaque(t,.045f)+opaque(t,.955f)+opaque(.045f,t)+opaque(.955f,t);
    }
    const bool tile = covered>=7 && std::min(width,height) >= .94f*std::max(width,height);
    // Only the outer contour touches the new background. Scan from all four
    // directions, skipping shadows and internal details such as white glyphs.
    // A relative alpha cutoff also works for translucent artwork.
    const unsigned cutoff=std::max(80u,peakAlpha*3/4);
    float tone=0, votes=0;
    const auto edge=[&](int x,int y,int dx,int dy) {
        for (; x>=left && x<=right && y>=top && y<=bottom; x+=dx,y+=dy) {
            const auto p=pixel(x,y), alpha=p>>24;
            if (alpha<cutoff) continue;
            const float a=static_cast<float>(alpha);
            const float r=((p>>16)&255)/a, g=((p>>8)&255)/a, b=(p&255)/a;
            const float luma=.213f*r+.715f*g+.072f*b;
            const float chroma=std::max({r,g,b})-std::min({r,g,b});
            // Prefer white behind saturated marks. Pale edges, white strokes
            // and very bright accents need the contrast of a charcoal face.
            const float score=luma-.14f*chroma;
            tone+=a*std::clamp((score-.66f)/.16f,-1.f,1.f);
            votes+=a;
            break;
        }
    };
    for (int x=left; x<=right; ++x) {
        edge(x,top,0,1);
        edge(x,bottom,0,-1);
    }
    for (int y=top; y<=bottom; ++y) {
        edge(left,y,1,0);
        edge(right,y,-1,0);
    }
    // Pre-framed artwork needs a matching backing under antialiased corners.
    const bool dark=tile ? tone<0 : tone>.08f*votes;
    constexpr int side=160;
    constexpr float margin=side*DockTileInset, face=side-2*margin, radius=face*DockTileRadius;
    const float scale=std::max(width,height)/(face*.765f);
    WidgetBitmap result{side,side,{}};
    result.pixels.resize(side*side);
    for (int y=0; y<side; ++y) for (int x=0; x<side; ++x) {
        const float dx=x+.5f-side/2, dy=y+.5f-side/2;
        const float qx=std::max(0.f,std::abs(dx)-face/2+radius);
        const float qy=std::max(0.f,std::abs(dy)-face/2+radius);
        const float mask=std::clamp(radius+.5f-std::sqrt(qx*qx+qy*qy),0.f,1.f);
        if (!mask) continue;
        const float u=(left+right)*.5f + dx*(tile ? width/face : scale);
        const float v=(top+bottom)*.5f + dy*(tile ? height/face : scale);
        const int ix=static_cast<int>(std::floor(u)), iy=static_cast<int>(std::floor(v));
        const float fx=u-ix, fy=v-iy;
        const auto a=pixel(ix,iy), b=pixel(ix+1,iy), c=pixel(ix,iy+1), d=pixel(ix+1,iy+1);
        const auto sample=[&](int shift) {
            auto channel=[&](std::uint32_t p){return float((p>>shift)&255);};
            return ((channel(a)*(1-fx)+channel(b)*fx)*(1-fy) +
                    (channel(c)*(1-fx)+channel(d)*fx)*fy);
        };
        const bool inside=tile || (u>=left-.5f && u<right+.5f && v>=top-.5f && v<bottom+.5f);
        const float bg=inside ? 1.f-sample(24)/255.f : 1.f;
        const float t=(dy+face/2)/face;
        const float base=dark ? 40-21*t : 255-9*t;
        const auto component=[&](int shift,float backdrop) {
            const float value=(inside ? sample(shift) : 0.f)+bg*backdrop;
            return static_cast<std::uint32_t>(std::clamp(value,0.f,255.f)*mask+.5f)<<shift;
        };
        result.pixels[y*side+x]=(static_cast<std::uint32_t>(255*mask+.5f)<<24) |
            component(16,base) | component(8,base+(dark?1:0)) | component(0,std::min(255.f,base+(dark?5:2)));
    }
    return result;
}
} // namespace lume::platform::windows
