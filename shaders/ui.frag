#version 450
#extension GL_GOOGLE_include_directive : require
#include "daylight.glsl"
#include "material.glsl"
layout(location=0) in vec2 uv;
layout(location=0) out vec4 output_color;
layout(set=2,binding=0) uniform sampler2D source;
layout(set=2,binding=1) uniform sampler2D optics;
vec3 backdrop(vec2 p) {
    if(u.backing.a==1.0)return u.backing.rgb;
    if(u.backing.a<0.0) {
        vec3 q=vec3(clamp(p,vec2(0),vec2(1)),1);
        vec2 at=vec2(dot(u.sourceX.xyz,q),dot(u.sourceY.xyz,q));
        vec4 color=textureLod(source,at,0.0);
        return mix(u.backing.rgb,color.rgb,color.a);
    }
    return textureLod(source,p,0.0).rgb;
}
vec3 linearRgb(vec3 c) {
    return mix(c/12.92,pow((c+.055)/1.055,vec3(2.4)),greaterThan(c,vec3(.04045)));
}
vec3 encodeRgb(vec3 light) {
    vec3 c=clamp(light,vec3(0),vec3(1));
    return mix(12.92*c,1.055*pow(c,vec3(1.0/2.4))-.055,greaterThan(c,vec3(.0031308)));
}
// D65 CIELCh. The two dot products are the cosines of the hue differences
// to the red and blue primaries, softened near the neutral axis.
vec2 spectralGain(vec3 rgb) {
    if(max(rgb.r,max(rgb.g,rgb.b))-min(rgb.r,min(rgb.g,rgb.b))<.0001)return vec2(1);
    vec3 xyz=mat3(.4124564,.2126729,.0193339, .3575761,.7151522,.1191920,
                  .1804375,.0721750,.9503041)*linearRgb(rgb) / vec3(.95047,1,1.08883);
    vec3 f=mix(xyz*(841.0/108.0)+16.0/116.0,pow(xyz,vec3(1.0/3.0)),
               greaterThan(xyz,vec3(216.0/24389.0)));
    vec2 ab=vec2(500.0*(f.x-f.y),200.0*(f.y-f.z));
    vec2 hue=ab*inversesqrt(64.0+dot(ab,ab));
    vec2 angle=vec2(dot(hue,vec2(.7660,.6428)),dot(hue,vec2(.5878,-.8090)));
    return min(vec2(1),1.0-.18*dot(hue,hue)+.18*angle);
}
vec4 opticalRay(float depth,int row) {
    int n=textureSize(optics,0).x;
    float f=max(0.0,depth*float(n)/u.shape.z-.5);
    int i=min(int(f),n-1);
    vec4 a=texelFetch(optics,ivec2(i,row),0);
    vec4 b=i+1<n?texelFetch(optics,ivec2(i+1,row),0):vec4(0,0,0,row==0?1.0:0.0);
    // A reflected ray has no transmitted coordinate. Never interpolate its
    // marker into an offset, including in the supplementary wavelength rows.
    vec4 blended=mix(a,b,i+1<n?fract(f):min(1.0,2.0*fract(f)));
    return mix(blended,fract(f)<.5?a:b,lessThan(min(a,b),vec4(-1e20)));
}
vec3 rayColor(vec2 base,vec2 axis,float depth,float travel,float green,float gain) {
    if(travel < -1e20)return u.edge.rgb;
    if(green >= -1e20)travel=mix(green,travel,gain);
    return backdrop(base+axis*max(-max(0.0,depth),travel));
}
float whiteLevel(vec3 c) {return min(c.r,min(c.g,c.b));}
float daylight(vec2 base,vec2 axis,float depth,float travel,float green,float gain) {
    float w=whiteLevel(rayColor(base,axis,depth,travel,green,gain));
    return w<=.04045?w/12.92:pow((w+.055)/1.055,2.4);
}
vec3 refracted(vec2 base,vec2 axis,float depth,vec2 gain) {
    if(depth>=u.shape.z)return linearRgb(backdrop(base));
    vec4 ray=opticalRay(depth,0);
    float power=1.0+u.lens.x*max(0.0,ray.a-1.0);
    vec3 mid=rayColor(base,axis,depth,ray.g,ray.g,1.0);
    if(u.shape.y==0.0 || u.backing.a==1.0)return linearRgb(mid)*power;
    vec3 red=rayColor(base,axis,depth,ray.r,ray.g,gain.x);
    vec3 blue=rayColor(base,axis,depth,ray.b,ray.g,gain.y);
    // Integrate the common achromatic part in linear light. Retain the RGB
    // residual at its own ray, so a uniform color is an exact fixed point.
    vec3 white=linearRgb(vec3(whiteLevel(red),whiteLevel(mid),whiteLevel(blue)));
    vec3 rgb=linearRgb(vec3(red.r,mid.g,blue.b))-white;
    int rows=textureSize(optics,0).y;
    if(rows==1) {
        rgb+=mat3(d65_3[0],d65_3[1],d65_3[2])*white;
    } else if(rows==2) {
        vec4 more=opticalRay(depth,1);
        rgb+=mat3(d65_5[0],d65_5[1],d65_5[2])*white;
        rgb+=d65_5[3]*daylight(base,axis,depth,more.x,ray.g,gain.x);
        rgb+=d65_5[4]*daylight(base,axis,depth,more.y,ray.g,gain.y);
    } else {
        rgb+=mat3(d65_15[0],d65_15[1],d65_15[2])*white;
        for(int j=0;j<3;++j) {
            vec4 more=opticalRay(depth,j+1);
            for(int k=0;k<4;++k) {
                int band=j*4+k;
                rgb+=d65_15[3+band]*daylight(base,axis,depth,more[k],ray.g,band<6?gain.x:gain.y);
            }
        }
    }
    return rgb*power;
}
void main() {
    int kind=int(u.viewport.w);
    vec2 halfsize=u.bounds.zw*0.5;
    vec2 p=(uv-0.5)*u.bounds.zw;
    vec2 q=abs(p)-halfsize+u.shape.x;
    float depth=u.shape.x-length(max(q,0.0))-min(max(q.x,q.y),0.0);
    // Positive interior distance. Differentiating a smooth maximum gives
    // the same mixing weight for the two surface normals.
    vec2 mergedNormal=vec2(0.0);
    float opacity=1.0;
    if(u.fusion.x < -1.5) {
        // Match fluid_depth in geometry.cpp. The first cap supplies the
        // free surface, the second vec4 carries wall reach and pressure.
        vec4 cap=u.circles[0];
        vec2 at=u.bounds.xy+uv*u.bounds.zw;
        vec2 delta=at-cap.xy;
        vec2 reach=u.circles[1].xy;
        vec2 push=u.circles[1].zw;
        vec2 local=at-u.walls.xy;
        vec2 gap=min(local,u.walls.zw-local);
        vec2 inward=mix(vec2(-1.0),vec2(1.0),lessThan(local,u.walls.zw*0.5));
        float force=length(push);
        float raw=length(delta);
        depth=cap.z-raw;
        opacity=cap.w;
        mergedNormal=delta/max(raw,0.0001);
        if(force>0.0001) {
            vec2 axis=push/force;
            float along=dot(axis,delta);
            float s=1.0-0.66*force;
            float k=1.0/s-s;
            vec2 warped=delta*s+axis*along*k;
            float radius=length(warped);
            float ellipse=cap.z-radius;
            vec2 gradient=(warped*s+axis*dot(axis,warped)*k)/max(radius,0.0001);
            float face=cap.z*(1.0-force)-along;
            float soft=cap.z*force;
            float h=clamp(0.5+0.5*(ellipse-face)/soft,0.0,1.0);
            depth=mix(ellipse,face,h)-soft*h*(1.0-h);
            mergedNormal=mix(gradient,axis,h);
        }
        float baseDepth=depth;
        vec2 baseNormal=mergedNormal;
        for(int i=0;i<2;++i) {
            if(reach[i]<=0.0 || gap[i]>=reach[i]) continue;
            float h=clamp(0.5-0.5*(baseDepth+gap[i])/reach[i],0.0,1.0);
            float shoulder=min(baseDepth+reach[i],mix(baseDepth,-gap[i],h)+reach[i]*h*(1.0-h));
            if(shoulder>depth) {
                depth=shoulder;
                vec2 side=i==0?vec2(inward.x,0.0):vec2(0.0,inward.y);
                mergedNormal=mix(baseNormal,side,h);
            }
        }
        float corner=u.fusion.z;
        if(gap.x<corner && gap.y<corner) {
            float cut=corner-length(vec2(corner)-gap);
            float fringe=0.5/u.viewport.z;
            opacity*=smoothstep(-fringe,fringe,cut);
        }
    } else if(u.fusion.x<0.0){
        vec4 arc=u.circles[0];
        vec4 span=u.circles[1];
        vec2 delta=u.bounds.xy+uv*u.bounds.zw-arc.xy;
        float radius=length(delta);
        if(span.z<=-1.0 || dot(delta,span.xy)>=span.z*radius) {
            depth=arc.w-abs(radius-arc.z);
            mergedNormal=delta*sign(radius-arc.z)/max(radius,0.0001);
        }else{
            vec2 across=vec2(-span.y,span.x);
            vec2 end=arc.z*(span.xy*span.z+across*(dot(delta,across)>=0.0?span.w:-span.w));
            vec2 local=delta-end;
            float cap=length(local);
            depth=arc.w-cap;
            mergedNormal=local/max(cap,0.0001);
        }
    }else if(u.fusion.x>0.0){
        // Some Vulkan compilers lower mix(a,b,1) to a+(b-a), losing every
        // bit of the first signed distance if a is a large sentinel.
        vec4 first=u.circles[0];
        vec2 initial=u.bounds.xy+uv*u.bounds.zw-first.xy;
        float initialRadius=length(initial);
        depth=first.z-initialRadius;
        mergedNormal=initial/max(initialRadius,0.0001);
        opacity=first.w;
        for(int i=1;i<int(u.fusion.x);++i){
            vec4 circle=u.circles[i];
            vec2 delta=u.bounds.xy+uv*u.bounds.zw-circle.xy;
            float radius=length(delta);
            float d=circle.z-radius;
            float k=max(u.fusion.y,0.0001);
            float h=clamp(0.5+0.5*(d-depth)/k,0.0,1.0);
            depth=mix(depth,d,h)+k*h*(1.0-h);
            mergedNormal=mix(mergedNormal,delta/max(radius,0.0001),h);
            opacity=mix(opacity,circle.w,h);
        }
    }
    if(u.fusion.x!=0.0){
        if(u.fusion.w>0.5){
            vec2 pos=u.bounds.xy+uv*u.bounds.zw-u.walls.xy;
            vec4 gap=vec4(pos.x,u.walls.z-pos.x,pos.y,u.walls.w-pos.y);
            vec2 outward[4]=vec2[4](vec2(-1,0),vec2(1,0),vec2(0,-1),vec2(0,1));
            float k=max(u.fusion.z,0.0001);
            for(int i=0;i<4;++i){
                float h=clamp(0.5+0.5*(depth-gap[i])/k,0.0,1.0);
                depth=mix(depth,gap[i],h)-k*h*(1.0-h);
                mergedNormal=mix(mergedNormal,outward[i],h);
            }
        }
        if(depth < -0.5/u.viewport.z){output_color=vec4(0.0);return;}
    }
    float aa=0.5/u.viewport.z;
    float coverage=smoothstep(-aa,aa,depth);
    if(kind==0){
        float inner=u.shape.y>0.0?smoothstep(u.shape.y-aa,u.shape.y+aa,depth):1.0;
        output_color=mix(u.edge,u.fill,inner);
        output_color.a*=coverage*opacity;
        return;
    }
    vec2 normal=any(greaterThan(q,vec2(0))) ? normalize(max(q,0.0))*sign(p)
        : abs(q.x)>abs(q.y) ? vec2(0,sign(p.y)) : vec2(sign(p.x),0);
    if(u.fusion.x!=0.0)normal=mergedNormal/max(length(mergedNormal),0.0001);
    vec2 base=(u.bounds.xy+uv*u.bounds.zw)/u.viewport.xy;
    vec2 axis=-normal/u.viewport.xy;
    float bevel=clamp(1.0-depth/u.shape.z,0.0,1.0);
    // The flat interior is a single native pixel sample. Fade the local
    // subpixel footprint to zero with the surface slope to avoid a soft seam.
    if(bevel<=0.0) {
        float f0=(u.lens.w-1.0)/(u.lens.w+1.0);
        output_color=vec4(mix(mix(backdrop(base),u.fill.rgb,u.fill.a),vec3(1),clamp(u.lens.y*f0*f0,0.0,1.0)),coverage*opacity);
        return;
    }
    float span=smoothstep(0.0,.32,bevel);
    vec2 gain=u.shape.y>0.0 && u.backing.a!=1.0?spectralGain(backdrop(base)):vec2(1);
    vec3 light=vec3(0);
    int count=int(u.lens.z);
    // Frost already integrates subpixel detail. Spend the full spatial
    // sample count at the steep outer wall and on every clear-glass ray.
    if(u.shape.w*u.viewport.z>=1.5 && bevel<.85)
        count=min(count,bevel<.5?1:2);
    for(int i=0;i<count;++i){
        float shift=((float(i)+0.5)/float(count)-0.5)*span/u.viewport.z;
        light+=refracted(base+axis*shift,axis,depth+shift,gain);
    }
    light=encodeRgb(light/float(count));
    float sparkle=pow(abs(dot(normal,normalize(vec2(-0.45,-1.0)))),4.0);
    float f0=(u.lens.w-1.0)/(u.lens.w+1.0);
    float fresnel=mix(f0*f0,1.0,pow(1.0-sqrt(max(0.0,1.0-bevel*bevel)),5.0));
    vec3 color=mix(light,u.fill.rgb,u.fill.a);
    color=mix(color,vec3(1.0),clamp(u.lens.y*(fresnel+sparkle*pow(bevel,5.0)),0.0,1.0));
    output_color=vec4(color,coverage*opacity);
}
