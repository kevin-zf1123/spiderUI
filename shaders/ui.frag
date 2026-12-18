#version 450
layout(location=0) in vec2 uv;
layout(location=0) out vec4 output_color;
layout(set=2,binding=0) uniform sampler2D source;
layout(set=2,binding=1) uniform sampler2D optics;
layout(set=3,binding=0,std140) uniform Material {
    vec4 bounds;
    vec4 viewport; // target width, height, device scale, primitive
    vec4 fill;
    vec4 edge;
    vec4 shape; // corner radius, outline width, optical bevel, roughness
    vec4 lens; // caustic intensity, highlight intensity, samples, index
    vec4 fusion; // circle count or -1 for an arc, union width, curvature, walls
    vec4 backing; // opaque when painting over a uniform base
    vec4 walls;
    vec4 circles[12]; // center, radius and coverage
} u;

// The two separable passes run once on the backdrop. Adjacent samples
// share a bilinear fetch at their weighted center. Optical rays then read
// the filtered image instead of sampling a coarse grid at the frost radius.
vec3 filterAxis(vec2 axis) {
    vec2 size = vec2(textureSize(source,0));
    vec2 center = gl_FragCoord.xy / size;
    float sigma = u.shape.w * u.viewport.z * inversesqrt(2.0);
    float falloff = 0.5 / max(sigma*sigma, 1e-12);
    int radius = int(min(ceil(3.0*sigma),dot(size,axis)));
    vec3 sum = textureLod(source,center,0.0).rgb;
    float norm = 1.0;
    for(int i=1; i<=radius; i+=2) {
        float d=float(i);
        float a=exp(-d*d*falloff);
        float b=i<radius?exp(-(d+1.0)*(d+1.0)*falloff):0.0;
        float weight=a+b;
        if(weight==0.0)break;
        vec2 stepUV=axis*(d+b/weight)/size;
        sum+=weight*(textureLod(source,center+stepUV,0.0).rgb+textureLod(source,center-stepUV,0.0).rgb);
        norm+=2.0*weight;
    }
    return sum/norm;
}
vec3 backdrop(vec2 p) {
    if(u.backing.a==1.0)return u.backing.rgb;
    return textureLod(source,p,0.0).rgb;
}
vec3 refracted(vec2 base,vec2 axis,float depth) {
    if(depth>=u.shape.z)return backdrop(base);
    vec4 ray = texture(optics,vec2(max(depth,0.0)/u.shape.z,0.5));
    vec3 rgb;
    for(int i=0;i<3;++i){
        float travel=ray[i];
        rgb[i] = travel<0.0 ? u.edge[i] : backdrop(base+axis*travel)[i];
    }
    // The alpha channel integrates ray energy falling inside one pixel.
    return rgb*(1.0+u.lens.x*max(0.0,ray.a-1.0));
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
    if(kind==4){vec4 c=texture(source,uv);output_color=vec4(mix(vec3(1.0),c.rgb,c.a*u.fill.a),1.0);return;}
    if(kind==2){output_color=texture(source,uv)*u.fill;return;}
    if(kind==1){output_color=vec4(u.fill.rgb,u.fill.a*texture(source,uv).a);return;}
    vec2 halfsize=u.bounds.zw*0.5;
    vec2 p=(uv-0.5)*u.bounds.zw;
    vec2 q=abs(p)-halfsize+u.shape.x;
    float depth=u.shape.x-length(max(q,0.0))-min(max(q.x,q.y),0.0);
    // Positive interior distance. Differentiating a smooth maximum gives
    // the same mixing weight for the two surface normals.
    vec2 mergedNormal=vec2(0.0);
    float opacity=1.0;
    if(u.fusion.x<0.0){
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
    vec3 light=vec3(0);
    int count=depth<u.shape.z+aa?int(u.lens.z):1;
    for(int i=0;i<count;++i){
        float shift=((float(i)+0.5)/float(count)-0.5)/u.viewport.z;
        light+=refracted(base+axis*shift,axis,depth+shift);
    }
    light/=float(count);
    float bevel=clamp(1.0-depth/u.shape.z,0.0,1.0);
    float sparkle=pow(abs(dot(normal,normalize(vec2(-0.45,-1.0)))),4.0);
    float f0=(u.lens.w-1.0)/(u.lens.w+1.0);
    float fresnel=mix(f0*f0,1.0,pow(1.0-sqrt(max(0.0,1.0-bevel*bevel)),5.0));
    vec3 color=mix(light,u.fill.rgb,u.fill.a);
    color=mix(color,vec3(1.0),clamp(u.lens.y*(fresnel+sparkle*pow(bevel,5.0)),0.0,1.0));
    output_color=vec4(color,coverage*opacity);
}
