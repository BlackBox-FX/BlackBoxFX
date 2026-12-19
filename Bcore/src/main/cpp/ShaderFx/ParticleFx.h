#pragma once
#include <string>
#include <cstdint>

// Only the main functions of the GLES 3 legacy/mobile additive and alpha
// variants shipped with CH 6.16.1. Unity may rewrite version/location lines.
// Ignore whitespace and leave unknown effects, multiply and UI shaders alone.
namespace fx { namespace particle {
inline bool enhance(std::string &src) {
    if (src.find("SV_Target0")==std::string::npos ||
        src.find("vs_COLOR0")==std::string::npos ||
        src.find("_MainTex")==std::string::npos ||
        src.find("bbfxEmber")!=std::string::npos ||
        src.find("_ClipRect")!=std::string::npos) return false;
    const auto begin=src.rfind("void main");
    if (begin==std::string::npos) return false;
    const auto end=src.find('}',begin);
    if (end==std::string::npos) return false;
    uint32_t id=2166136261u;
    for (size_t i=begin;i<=end;++i) {
        unsigned char c=src[i];
        if (c>32) id=(id^c)*16777619u;
    }
    switch(id) {
        case 0x3eb32a5f: case 0x78d17fb9: case 0x0ed2727e: case 0xefeb86ce:
        case 0x81d0aa5e: case 0xf5cc6cc0: case 0xf26ed8a9: case 0x46837ca7:
        case 0x3194ece8: case 0xc48d9762: break;
        default: return false;
    }
    // Keep Unity's original output (including fog, depth fade and texture
    // atlas coordinates). No additional texture fetches or scene copies.
    src.insert(end+1,R"FX(
uniform highp vec3 bbfxEmber;
void main() {
    bbfxSource();
    if (bbfxEmber.x <= 0.0) return;
    highp vec3 rgb = max(vec3(SV_Target0.rgb),vec3(0.0));
    highp float a = clamp(float(SV_Target0.a),0.0,1.0);
    // A temporary preview only reaches actual matched fragment programs.
    if (bbfxEmber.z < 0.0) {
        SV_Target0.rgb = vec3(1.0,0.015,0.72);
        SV_Target0.a = min(a*2.8,1.0);
        return;
    }
    highp float peak = max(max(rgb.r,rgb.g),rgb.b);
    highp float low = min(min(rgb.r,rgb.g),rgb.b);
    highp float core = smoothstep(0.08,0.94,peak*a);
    highp float chroma = (peak-low)/max(peak,0.001);
    highp float fringe = 4.0*a*(1.0-a);
    highp float feather = min(fwidth(a),0.5);
    highp float flow = 0.0;
    if (bbfxEmber.z > 0.0) {
        highp vec2 uv = vs_TEXCOORD0.xy;
        highp float phase = bbfxEmber.y;
        highp float wave = sin(dot(uv,vec2(14.0,-9.0))+phase);
        flow = sin(dot(uv,vec2(8.0,18.0))-phase+1.7*wave);
        flow *= 1.0-smoothstep(0.02,0.12,max(fwidth(uv.x),fwidth(uv.y)));
    }
    // Separate the luminous center and the translucent, saturated skirt of the
    // sprite. Leave zero-coverage texels and black unchanged.
    highp vec3 hue = max(rgb-(peak-rgb)*0.32*chroma*(1.0-core),vec3(0.0));
    highp vec3 lit = hue*(1.0+0.58*fringe+0.18*core+0.34*flow*fringe);
    lit += (vec3(peak)-hue)*0.40*core*core;
    lit /= 1.0+0.38*max(max(lit.r,max(lit.g,lit.b))-0.82,0.0);
    highp float amount = bbfxEmber.x * smoothstep(0.0,0.045,a);
    highp float glow = smoothstep(0.06,0.65,peak);
    highp float veil = a*(1.0-a)*(0.78*glow+0.20*flow*glow-0.25*feather);
    SV_Target0.rgb = mix(rgb,lit,amount);
    SV_Target0.a = clamp(a+amount*veil,0.0,1.0);
}
)FX");
    src.replace(begin, sizeof("void main")-1, "void bbfxSource");
    return true;
}
}}
