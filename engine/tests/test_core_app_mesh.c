#include "test_framework.h"

#include "../apps/core_app/core_app_mesh.h"

#include <string.h>

/* Two scene vertices in the 32-byte contract: pos3 + normal3 + uv2. */
static void scene_vertices(u8 out[64]) {
    const f32 first[8] = {1.0f, 2.0f, 3.0f, 0.0f, 1.0f, 0.0f, 0.25f, 0.75f};
    const f32 second[8] = {-4.0f, 5.5f, -6.5f, 0.0f, 0.0f, 1.0f, 0.5f, 0.125f};
    memcpy(out, first, sizeof(first));
    memcpy(out + 32u, second, sizeof(second));
}

TEST(mesh_convert_reads_the_32_byte_scene_layout) {
    u8 source[64];
    MeshVertex out[2];
    scene_vertices(source);
    memset(out, 0, sizeof(out));
    ASSERT_TRUE(core_app_mesh_convert_vertices(source, 2u, out, 2u));
    /* Field order is the contract: a flat memcpy over a 32-byte source would
     * land the second vertex's position inside the first vertex's UVs. */
    ASSERT_EQ(out[0].px, 1.0f);
    ASSERT_EQ(out[0].py, 2.0f);
    ASSERT_EQ(out[0].pz, 3.0f);
    ASSERT_EQ(out[0].ny, 1.0f);
    ASSERT_EQ(out[0].u, 0.25f);
    ASSERT_EQ(out[0].v, 0.75f);
    ASSERT_EQ(out[1].px, -4.0f);
    ASSERT_EQ(out[1].py, 5.5f);
    ASSERT_EQ(out[1].pz, -6.5f);
    ASSERT_EQ(out[1].nz, 1.0f);
    ASSERT_EQ(out[1].u, 0.5f);
    ASSERT_EQ(out[1].v, 0.125f);
    ASSERT_EQ(out[0].material, 0u);
    ASSERT_EQ(out[1].material, 0u);
}

TEST(mesh_convert_rejects_capacity_overflow_without_writing) {
    u8 source[64];
    MeshVertex out[2];
    MeshVertex before[2];
    scene_vertices(source);
    memset(out, 0, sizeof(out));
    memset(before, 0, sizeof(before));
    ASSERT_FALSE(core_app_mesh_convert_vertices(source, 3u, out, 2u));
    ASSERT_EQ(memcmp(out, before, sizeof(out)), 0);
}

TEST(mesh_convert_rejects_null_source_for_nonzero_count) {
    MeshVertex out[1];
    ASSERT_FALSE(core_app_mesh_convert_vertices(NULL, 1u, out, 1u));
    ASSERT_TRUE(core_app_mesh_convert_vertices(NULL, 0u, out, 1u));
}

TEST(animated_normals_use_inverse_transpose_for_all_basis_vectors) {
    const Quat rotation = {{0.0f, 0.6f, 0.0f, 0.8f}};
    const Vec3 scale = {{1.0f, 1.0f, 1.0f}};
    Vec3 normal = core_app_mesh_transform_normal(rotation, scale, vec3(1.0f, 0.0f, 0.0f));
    ASSERT_FLOAT_EQ(normal.e[0], 0.28f, 1e-5f);
    ASSERT_FLOAT_EQ(normal.e[1], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(normal.e[2], -0.96f, 1e-5f);
    normal = core_app_mesh_transform_normal(rotation, scale, vec3(0.0f, 1.0f, 0.0f));
    ASSERT_FLOAT_EQ(normal.e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(normal.e[1], 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(normal.e[2], 0.0f, 1e-6f);
    normal = core_app_mesh_transform_normal(rotation, scale, vec3(0.0f, 0.0f, 1.0f));
    ASSERT_FLOAT_EQ(normal.e[0], 0.96f, 1e-5f);
    ASSERT_FLOAT_EQ(normal.e[1], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(normal.e[2], 0.28f, 1e-5f);
    normal = core_app_mesh_transform_normal(rotation, vec3(2.0f, 1.0f, 0.5f),
                                            vec3(1.0f, 0.0f, 0.0f));
    const f32 ex = 0.28f / 2.0f, ez = -0.96f / 2.0f;
    const f32 length = sqrtf(ex * ex + ez * ez);
    ASSERT_FLOAT_EQ(normal.e[0], ex / length, 1e-5f);
    ASSERT_FLOAT_EQ(normal.e[2], ez / length, 1e-5f);
    const Vec3 fallback = core_app_mesh_transform_normal(rotation, vec3(0.0f, 1.0f, 1.0f),
                                                          vec3(0.0f, 0.0f, 1.0f));
    ASSERT_FLOAT_EQ(fallback.e[2], 1.0f, 0.0f);
}

TEST(animated_normals_scale_before_rotation_and_preserve_tangent_perpendicularity) {
    const Quat rotation = {{0.0f, 0.6f, 0.0f, 0.8f}};
    const Vec3 scale = {{2.0f, 1.0f, 0.5f}};
    Vec3 normal = core_app_mesh_transform_normal(rotation, scale, vec3(1.0f, 1.0f, 0.0f));
    ASSERT_FLOAT_EQ(normal.e[0], 0.125220f, 1e-5f);
    ASSERT_FLOAT_EQ(normal.e[1], 0.894427f, 1e-5f);
    ASSERT_FLOAT_EQ(normal.e[2], -0.429325f, 1e-5f);
    normal = core_app_mesh_transform_normal(rotation, scale, vec3(0.0f, 0.0f, 1.0f));
    ASSERT_FLOAT_EQ(normal.e[0], 0.96f, 1e-5f);
    ASSERT_FLOAT_EQ(normal.e[1], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(normal.e[2], 0.28f, 1e-5f);
    const Vec3 tangent = vec3(1.0f, -1.0f, 2.0f);
    const Vec3 scaled_tangent = vec3(tangent.e[0] * scale.e[0],
                                     tangent.e[1] * scale.e[1],
                                     tangent.e[2] * scale.e[2]);
    const Vec3 transformed_tangent = quat_rotate_vec3(rotation, scaled_tangent);
    normal = core_app_mesh_transform_normal(rotation, scale, vec3(1.0f, 1.0f, 0.0f));
    ASSERT_FLOAT_EQ(vec3_dot(normal, transformed_tangent), 0.0f, 1e-5f);
}

TEST(animated_large_finite_normals_normalize_without_overflow) {
    Vec3 normal = core_app_mesh_transform_normal(QUAT_IDENTITY, vec3(1.0f, 1.0f, 1.0f),
                                                 vec3(1e30f, 0.0f, 0.0f));
    ASSERT_FLOAT_EQ(normal.e[0], 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(normal.e[1], 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(normal.e[2], 0.0f, 0.0f);

    const Quat rotation = {{0.0f, 0.6f, 0.0f, 0.8f}};
    const Vec3 input = vec3(1e30f, -2e30f, 0.5e30f);
    const Mat4 m = mat4_from_quat(rotation);
    const double x = (double)input.e[0] / 2.0;
    const double y = input.e[1];
    const double z = (double)input.e[2] / 0.5;
    const double tx = m.e[0][0] * x + m.e[1][0] * y + m.e[2][0] * z;
    const double ty = m.e[0][1] * x + m.e[1][1] * y + m.e[2][1] * z;
    const double tz = m.e[0][2] * x + m.e[1][2] * y + m.e[2][2] * z;
    const double length = sqrt(tx * tx + ty * ty + tz * tz);
    normal = core_app_mesh_transform_normal(rotation, vec3(2.0f, 1.0f, 0.5f), input);
    ASSERT_FLOAT_EQ(normal.e[0], tx / length, 1e-6);
    ASSERT_FLOAT_EQ(normal.e[1], ty / length, 1e-6);
    ASSERT_FLOAT_EQ(normal.e[2], tz / length, 1e-6);
}

TEST_MAIN_BEGIN()
    RUN_TEST(mesh_convert_reads_the_32_byte_scene_layout);
    RUN_TEST(animated_large_finite_normals_normalize_without_overflow);
    RUN_TEST(mesh_convert_rejects_capacity_overflow_without_writing);
    RUN_TEST(mesh_convert_rejects_null_source_for_nonzero_count);
    RUN_TEST(animated_normals_use_inverse_transpose_for_all_basis_vectors);
    RUN_TEST(animated_normals_scale_before_rotation_and_preserve_tangent_perpendicularity);
TEST_MAIN_END()
