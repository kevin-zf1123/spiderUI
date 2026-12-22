#version 450
layout(set=1,binding=0,std140) uniform VertexData {
    vec4 bounds;
    vec4 viewport;
    vec4 basis;
    vec4 weight;
} u;
layout(location=0) out vec2 uv;
void main() {
    if (u.weight.w > 0.0) {
        // Inextensible paper runs down a cylindrical fold and continues
        // on the reverse tangent. Each of the 72 strips uses the original
        // material coordinates, with a small perspective lift at the lip.
        uv=vec2(float(gl_VertexIndex & 1),1.0-float(gl_VertexIndex >> 1)/72.0);
        float fold=u.weight.x+(uv.x-0.5)*u.weight.z;
        float radius=u.weight.y;
        float travel=max(fold-uv.y,0.0);
        float a=min(3.14159265,travel/radius);
        float v=uv.y+travel-radius*sin(a)+max(0.0,travel-3.14159265*radius);
        float z=radius*(1.0-cos(a));
        float w=1.0-0.27*z;
        vec2 local=(vec2(uv.x,v)-0.5*(1.0-w))*u.bounds.zw;
        vec2 p=(u.bounds.xy*w+u.basis.xy*local.x+u.basis.zw*local.y)/u.viewport.xy;
        gl_Position=vec4(2.0*p.x-w,w-2.0*p.y,0.0,w);
        return;
    }
    uv = vec2(gl_VertexIndex & 1, (gl_VertexIndex >> 1) & 1);
    vec2 point = uv * u.bounds.zw;
    vec2 p = (u.bounds.xy + u.basis.xy * point.x + u.basis.zw * point.y) / u.viewport.xy;
    float w = dot(u.weight.xyz,vec3(uv,1.0));
    gl_Position = vec4(2.0*p.x-w,w-2.0*p.y,0.0,w);
}
