//!HOOK MAIN
//!BIND HOOKED
//!DESC Anime Line Enhance

float luma(vec3 rgb) {
    return dot(rgb, vec3(0.2126, 0.7152, 0.0722));
}

vec4 hook() {
    vec2 px = HOOKED_pt;
    vec4 center = HOOKED_tex(HOOKED_pos);

    float tl = luma(HOOKED_tex(HOOKED_pos + vec2(-px.x, -px.y)).rgb);
    float tc = luma(HOOKED_tex(HOOKED_pos + vec2(0.0,   -px.y)).rgb);
    float tr = luma(HOOKED_tex(HOOKED_pos + vec2(px.x,  -px.y)).rgb);
    float ml = luma(HOOKED_tex(HOOKED_pos + vec2(-px.x,  0.0 )).rgb);
    float mc = luma(center.rgb);
    float mr = luma(HOOKED_tex(HOOKED_pos + vec2(px.x,   0.0 )).rgb);
    float bl = luma(HOOKED_tex(HOOKED_pos + vec2(-px.x,  px.y)).rgb);
    float bc = luma(HOOKED_tex(HOOKED_pos + vec2(0.0,    px.y)).rgb);
    float br = luma(HOOKED_tex(HOOKED_pos + vec2(px.x,   px.y)).rgb);

    float gx = (-tl - 2.0 * ml - bl) + (tr + 2.0 * mr + br);
    float gy = (-tl - 2.0 * tc - tr) + (bl + 2.0 * bc + br);
    float edge = clamp(sqrt(gx * gx + gy * gy) * 1.15, 0.0, 1.0);

    float blur = (tc + ml + mr + bc + 0.5 * (tl + tr + bl + br)) / 6.0;
    float darkLine = clamp((blur - mc) * 3.0, 0.0, 0.14);
    float sharpDelta = (mc - blur) * (0.28 + 0.25 * edge);
    float targetLuma = max(mc + sharpDelta - darkLine * edge, 0.0);

    float scale = mc > 1e-4 ? clamp(targetLuma / mc, 0.7, 1.35) : 1.0;
    vec3 outRgb = max(center.rgb * mix(1.0, scale, 0.85), vec3(0.0));
    return vec4(outRgb, center.a);
}
