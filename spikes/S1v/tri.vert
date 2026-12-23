#version 450
/* S1v vertex shader: one full-screen-ish triangle, vertex colors baked in.
 * No vertex buffers: positions come from gl_VertexIndex, so the pipeline has
 * an empty vertex-input state and the draw is vkCmdDraw(3, 1, 0, 0). */

const vec2 positions[3] = vec2[3](
    vec2(-0.60, -0.60),
    vec2( 0.60, -0.60),
    vec2( 0.00,  0.72)
);

const vec3 colors[3] = vec3[3](
    vec3(1.00, 0.05, 0.05), /* red   */
    vec3(0.05, 1.00, 0.05), /* green */
    vec3(0.10, 0.20, 1.00)  /* blue  */
);

out gl_PerVertex {
    vec4 gl_Position;
};

layout(location = 0) out vec3 v_col;

void main() {
    gl_Position = vec4(positions[gl_VertexIndex], 0.0, 1.0);
    v_col = colors[gl_VertexIndex];
}
