#version 450
layout(set=1,binding=0,std140) uniform VertexData {
    vec4 bounds;
    vec4 viewport;
    vec4 basis;
    vec4 weight;
} u;
layout(location=0) out vec2 uv;
void main() {
    uv = vec2(gl_VertexIndex & 1, (gl_VertexIndex >> 1) & 1);
    vec2 point = uv * u.bounds.zw;
    vec2 p = (u.bounds.xy + u.basis.xy * point.x + u.basis.zw * point.y) / u.viewport.xy;
    float w = dot(u.weight.xyz,vec3(uv,1.0));
    gl_Position = vec4(2.0*p.x-w,w-2.0*p.y,0.0,w);
}
