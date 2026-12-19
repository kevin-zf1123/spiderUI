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
    vec4 sourceX, sourceY; // screen UV to the original image when backing.a < 0
} u;
