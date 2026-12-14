#version 450
layout(location=0) in vec2 uv;
layout(location=0) out vec4 pixel;
layout(binding=0) uniform sampler2D game;
layout(binding=1) uniform sampler2D overlay;
layout(push_constant) uniform Placement { int mode; float edgeX; float edgeY; } pc;
void main(){
    vec3 c=texture(game,uv).rgb;
    vec4 mask=texture(overlay,uv);
    bool outside=any(greaterThan(abs(uv-.5),vec2(pc.edgeX,pc.edgeY)));
    if(pc.mode==1 || (pc.mode==2 && outside))c=mix(c,mask.rgb,mask.a);
    pixel=vec4(c,1.);
}
