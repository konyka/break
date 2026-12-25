#include "core_app_mesh.h"

#include <scene/scene_serial.h>

/* The scene contract is 32 bytes (pos3 + normal3 + uv2) while MeshVertex is
 * 36 (the same fields plus a material index), so a flat copy would misalign
 * every vertex. This conversion is pure and unit-tested separately so the
 * stride rule has a regression test independent of any device. */
bool core_app_mesh_convert_vertices(const u8 *vertices, u32 vertex_count,
                                   MeshVertex *out, u32 capacity) {
    if (vertex_count != 0u && !vertices) return false;
    if (!out || vertex_count > capacity) return false;
    for (u32 i = 0u; i < vertex_count; ++i) {
        const f32 *source = (const f32 *)(vertices + (usize)i * BSCN_MESH_VERTEX_STRIDE);
        MeshVertex *target = &out[i];
        target->px = source[0];
        target->py = source[1];
        target->pz = source[2];
        target->nx = source[3];
        target->ny = source[4];
        target->nz = source[5];
        target->material = 0u;
        target->u = source[6];
        target->v = source[7];
    }
    return true;
}


Vec3 core_app_mesh_transform_normal(Quat rotation, Vec3 scale, Vec3 normal) {
    if (fabsf(scale.e[0]) < 1e-8f || fabsf(scale.e[1]) < 1e-8f ||
        fabsf(scale.e[2]) < 1e-8f) {
        return normal;
    }
    const Vec3 scaled = {{
        normal.e[0] / scale.e[0],
        normal.e[1] / scale.e[1],
        normal.e[2] / scale.e[2]
    }};
    const Mat4 m = mat4_from_quat(rotation);
    Vec3 out = {{
        m.e[0][0] * scaled.e[0] + m.e[1][0] * scaled.e[1] + m.e[2][0] * scaled.e[2],
        m.e[0][1] * scaled.e[0] + m.e[1][1] * scaled.e[1] + m.e[2][1] * scaled.e[2],
        m.e[0][2] * scaled.e[0] + m.e[1][2] * scaled.e[1] + m.e[2][2] * scaled.e[2]
    }};
    const f32 length_squared = vec3_dot(out, out);
    if (isfinite(length_squared)) {
        return length_squared > 1e-12f ? vec3_normalize(out) : normal;
    }
    const double x = (double)normal.e[0] / scale.e[0];
    const double y = (double)normal.e[1] / scale.e[1];
    const double z = (double)normal.e[2] / scale.e[2];
    const double wide_x = m.e[0][0] * x + m.e[1][0] * y + m.e[2][0] * z;
    const double wide_y = m.e[0][1] * x + m.e[1][1] * y + m.e[2][1] * z;
    const double wide_z = m.e[0][2] * x + m.e[1][2] * y + m.e[2][2] * z;
    const double wide_length_squared = wide_x * wide_x + wide_y * wide_y + wide_z * wide_z;
    if (!(wide_length_squared > 1e-12) || !isfinite(wide_length_squared)) return normal;
    const double inv_length = 1.0 / sqrt(wide_length_squared);
    return vec3((f32)(wide_x * inv_length), (f32)(wide_y * inv_length),
                (f32)(wide_z * inv_length));
}
