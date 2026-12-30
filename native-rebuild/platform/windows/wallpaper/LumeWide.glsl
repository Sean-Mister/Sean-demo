//!PARAM lumetime
//!TYPE float
//!MINIMUM 0
//!MAXIMUM 1440
0

//!HOOK MAIN
//!BIND HOOKED
//!WIDTH OUTPUT.w
//!HEIGHT OUTPUT.h
//!DESC Lume - window clock

// Pixel coordinates refer to the original 2160 by 1212 artwork.
float lumeStroke(vec2 p, vec2 a, vec2 b) {
    vec2 d=b-a;
    return length(p-a-d*clamp(dot(p-a,d)/dot(d,d),0.0,1.0));
}
float lumeDigit(vec2 p,int value) {
    const int bits[10]=int[10](63,6,91,79,102,109,125,7,127,111);
    int mask=bits[value];
    float d=999.0;
    if((mask&1)!=0)d=min(d,lumeStroke(p,vec2(-6,-24),vec2(6,-24)));
    if((mask&2)!=0)d=min(d,lumeStroke(p,vec2(8,-22),vec2(8,-2)));
    if((mask&4)!=0)d=min(d,lumeStroke(p,vec2(8,2),vec2(8,22)));
    if((mask&8)!=0)d=min(d,lumeStroke(p,vec2(-6,24),vec2(6,24)));
    if((mask&16)!=0)d=min(d,lumeStroke(p,vec2(-8,2),vec2(-8,22)));
    if((mask&32)!=0)d=min(d,lumeStroke(p,vec2(-8,-22),vec2(-8,-2)));
    if((mask&64)!=0)d=min(d,lumeStroke(p,vec2(-6,0),vec2(6,0)));
    return d;
}
vec4 hook() {
    vec2 uv=HOOKED_pos;
    // Project into the original artwork before replacing the reflected time.
    // Match centered cover on the laptop, with the desk framing on 32:9.
    float aspect=target_size.x/target_size.y;
    float ratio=aspect/(2160.0/1212.0);
    vec2 visible=min(vec2(1.0),vec2(ratio,1.0/ratio));
    vec2 anchor=vec2(0.5,aspect>3.0?0.437:0.5);
    uv=uv*visible+(vec2(1.0)-visible)*anchor;
    vec2 p=uv*vec2(2160.0,1212.0)-vec2(676.0,433.0);
    vec4 col=HOOKED_tex(uv);
    p.y+=p.x*0.077;
    if(abs(p.x)<79.0 && abs(p.y)<45.0){
        vec2 stepY=vec2(0,1.0/1212.0);
        vec4 base=mix(HOOKED_tex(uv-stepY*(p.y+37.0)),HOOKED_tex(uv-stepY*(p.y-37.0)),smoothstep(-37.0,37.0,p.y));
        float edge=(1.0-smoothstep(64.0,78.0,abs(p.x)))*(1.0-smoothstep(30.0,38.0,abs(p.y)));
        col=mix(col,base,edge);
        int hm=int(lumetime+0.5);
        float dist=min(length(vec2(p.x,abs(p.y)-12.0))-1.1,120.0);
        dist=min(dist,lumeDigit(p+vec2(48,0),hm/600));
        dist=min(dist,lumeDigit(p+vec2(21,0),hm/60%10));
        dist=min(dist,lumeDigit(p-vec2(21,0),hm%60/10));
        dist=min(dist,lumeDigit(p-vec2(48,0),hm%10));
        col.rgb=mix(col.rgb,vec3(1,.962,.912),0.72*(1.0-smoothstep(1.2,2.65,dist)));
    }
    return col;
}
