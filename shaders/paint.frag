#version 450
#extension GL_GOOGLE_include_directive : require
#include "material.glsl"
layout(location=0) in vec2 uv;
layout(location=0) out vec4 output_color;
layout(set=2,binding=0) uniform sampler2D source;
layout(set=2,binding=1) uniform sampler2D colorCube;

// Two bilinear samples interpolate a 3D profile transform. Address texel
// centres so interpolation cannot cross into the next slice at a cube edge.
vec3 cubeSlice(vec2 rg, float b) {
    vec2 tile=vec2(mod(b,8.0),floor(b/8.0));
    vec2 p=(tile*u.sourceX.x+rg+0.5)*u.sourceX.yz;
    return textureLod(colorCube,p,0.0).rgb;
}
vec4 imageColor() {
    vec4 c=texture(source,uv);
    if(u.sourceX.x>0.0) {
        float last=u.sourceX.x-1.0;
        vec3 p=clamp(c.rgb,0.0,1.0)*last;
        float b=floor(p.b);
        c.rgb=mix(cubeSlice(p.rg,b),cubeSlice(p.rg,min(b+1.0,last)),p.b-b);
    }
    return c;
}
// The two separable passes run once on the backdrop. Adjacent samples
// share a bilinear fetch at their weighted center. Optical rays then read
// the filtered image instead of sampling a coarse grid at the frost radius.
vec3 filterColor(vec2 p) {
    vec4 color=textureLod(source,p,0.0);
    return u.backing.a<0.0?mix(u.backing.rgb,color.rgb,color.a):color.rgb;
}
vec3 filterAxis(vec2 axis) {
    vec2 size = vec2(textureSize(source,0));
    // Only the first pass of a cropped image has a nonzero source origin.
    vec2 center = (gl_FragCoord.xy + u.sourceX.xy) / size;
    int pairs=int(u.lens.z);
    if(pairs>0) {
        vec3 value=filterColor(center);
        vec2 unit=axis/size;
        for(int i=0;i<pairs;++i) {
            vec4 taps=u.circles[i/2];
            vec2 tap=(i&1)==0?taps.xy:taps.zw;
            vec2 delta=tap.x*unit;
            value+=tap.y*(filterColor(center+delta)+filterColor(center-delta));
        }
        return value*u.lens.x;
    }
    float sigma = u.shape.w * u.viewport.z * inversesqrt(2.0);
    float falloff = 0.5 / max(sigma*sigma, 1e-12);
    int radius = int(min(ceil(3.0*sigma),dot(size,axis)));
    vec3 sum = filterColor(center);
    float norm = 1.0;
    for(int i=1; i<=radius; i+=2) {
        float d=float(i);
        float a=exp(-d*d*falloff);
        float b=i<radius?exp(-(d+1.0)*(d+1.0)*falloff):0.0;
        float weight=a+b;
        if(weight==0.0)break;
        vec2 stepUV=axis*(d+b/weight)/size;
        sum+=weight*(filterColor(center+stepUV)+filterColor(center-stepUV));
        norm+=2.0*weight;
    }
    return sum/norm;
}
bool insideMask(vec2 p) {
    return all(greaterThanEqual(p,vec2(0))) && all(lessThan(p,vec2(1))) && textureLod(source,p,0.0).a>0.5;
}
void main() {
    int kind=int(u.viewport.w);
    if(kind==6 || kind==7) {
        output_color=vec4(filterAxis(kind==6?vec2(1,0):vec2(0,1)),1.0);
        return;
    }
    if(kind==5) {
        vec2 dx=dFdx(uv)*u.viewport.z, dy=dFdy(uv)*u.viewport.z;
        bool rim=insideMask(uv) && !(insideMask(uv+dx) && insideMask(uv-dx) &&
                                    insideMask(uv+dy) && insideMask(uv-dy));
        float stripe=step(4.0,mod((gl_FragCoord.x+gl_FragCoord.y)/u.viewport.z-u.shape.y,8.0));
        output_color=vec4(vec3(stripe),rim?1.0:0.0);
        return;
    }
    if(kind==4){vec4 c=imageColor();output_color=vec4(mix(vec3(1.0),c.rgb,c.a*u.fill.a),1.0);return;}
    if(kind==2){
        vec4 texel=imageColor();
        if(u.fusion.w>0.0){
            float fold=u.fusion.x+(uv.x-.5)*u.fusion.z;
            float a=clamp((fold-uv.y)/u.fusion.y,0.0,3.14159265);
            float normal=cos(a);
            bool back=u.fusion.w>2.5;
            if(back!=(normal<0.0))discard;
            if(!back&&u.fusion.w>1.5){
                output_color=vec4(texel.rgb,texel.a*u.fill.a*smoothstep(0.0,.92,normal));
                return;
            }
            float light=.78+.22*abs(normal)+.035*sin(2.0*a);
            vec3 stock=back?vec3(.97,.965,.94):vec3(1.0);
            output_color=vec4(mix(stock,texel.rgb,texel.a)*light,u.fill.a);
            return;
        }
        output_color=texel*u.fill;return;
    }
    if(kind==1){output_color=vec4(u.fill.rgb,u.fill.a*texture(source,uv).a);return;}
    // Axis-aligned and transformed rectangles with square corners.
    vec2 gap=min(uv,1.0-uv)*u.bounds.zw;
    float aa=.5/u.viewport.z;
    output_color=u.fill;
    output_color.a*=smoothstep(-aa,aa,min(gap.x,gap.y));
}
