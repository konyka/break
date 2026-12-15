#include "test_framework.h"

#include <math.h>
#include <movie/movie_camera_flow_node.h>

static MovieCameraFlowHost make_host(void) {
    MovieCameraFlowHost host;
    memset(&host, 0, sizeof(host));
    host.entity_is_local_player = true;
    host.camera.position = (MovieVec3){1.0f, 2.0f, 3.0f};
    host.camera.direction = (MovieVec3){0.0f, 1.0f, 0.0f};
    host.camera.ypr = (MovieVec3){0.1f, 0.2f, 0.3f};
    return host;
}

static MovieCameraFlowInputs make_inputs(void) {
    MovieCameraFlowInputs inputs;
    memset(&inputs, 0, sizeof(inputs));
    inputs.position = (MovieVec3){4.0f, 5.0f, 6.0f};
    inputs.direction = (MovieVec3){2.0f, 0.0f, 0.0f};
    inputs.roll = 0.7f;
    inputs.yaw = 0.8f;
    inputs.pitch = -0.4f;
    inputs.active = true;
    return inputs;
}

TEST(initialize_follows_each_nodes_regular_update_policy) {
    MovieCameraFlowHost host = make_host();
    MovieCameraFlowInputs inputs = make_inputs();
    inputs.active = false;
    movie_camera_flow_node_initialize(MOVIE_CAMERA_FLOW_CAMERA, &host, &inputs);
    ASSERT_FALSE(host.regularly_updated);
    movie_camera_flow_node_initialize(MOVIE_CAMERA_FLOW_YPR, &host, &inputs);
    ASSERT_TRUE(host.regularly_updated);
    inputs.active = true;
    movie_camera_flow_node_initialize(MOVIE_CAMERA_FLOW_CAMERA, &host, &inputs);
    ASSERT_TRUE(host.regularly_updated);
}

TEST(camera_activate_reads_only_active_ports_and_normalizes_direction) {
    MovieCameraFlowHost host = make_host();
    MovieCameraFlowInputs inputs = make_inputs();
    movie_camera_flow_node_activate(MOVIE_CAMERA_FLOW_CAMERA, &host, &inputs, 1u);
    ASSERT_EQ(host.apply_count, 1u);
    ASSERT_FLOAT_EQ(host.camera.position.x, 4.0f, 0.0f);
    ASSERT_FLOAT_EQ(host.camera.position.y, 5.0f, 0.0f);
    ASSERT_FLOAT_EQ(host.camera.position.z, 6.0f, 0.0f);
    ASSERT_FLOAT_EQ(host.camera.direction.x, 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(host.camera.direction.y, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(host.camera.direction.z, 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(host.camera.ypr.z, 0.3f, 1e-6f);
    movie_camera_flow_node_activate(MOVIE_CAMERA_FLOW_CAMERA, &host, &inputs, 2u | 4u);
    ASSERT_EQ(host.apply_count, 2u);
    ASSERT_FLOAT_EQ(host.camera.position.x, 4.0f, 0.0f);
    ASSERT_FLOAT_EQ(host.camera.direction.x, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(host.camera.direction.y, 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(host.camera.direction.z, 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(host.camera.ypr.z, 0.7f, 1e-6f);
    ASSERT_FLOAT_EQ(host.applied.ypr.x, -1.57079632679f, 1e-5f);
}

TEST(camera_zero_direction_preserves_camera_but_active_port_still_applies) {
    MovieCameraFlowHost host = make_host();
    MovieCameraFlowInputs inputs = make_inputs();
    MovieCameraFlowCamera before = host.camera;
    inputs.direction = (MovieVec3){0.0f, 0.0f, 0.0f};
    inputs.active = false;
    host.regularly_updated = true;
    movie_camera_flow_node_activate(MOVIE_CAMERA_FLOW_CAMERA, &host, &inputs, 1u | 2u | 4u | 8u);
    ASSERT_EQ(host.apply_count, 0u);
    ASSERT_FALSE(host.regularly_updated);
    ASSERT_FLOAT_EQ(host.camera.position.x, before.position.x, 0.0f);
    ASSERT_FLOAT_EQ(host.camera.direction.y, before.direction.y, 0.0f);
    ASSERT_FLOAT_EQ(host.camera.ypr.z, before.ypr.z, 0.0f);
}

TEST(update_returns_the_current_camera_outputs_only_for_the_local_entity) {
    MovieCameraFlowHost host = make_host();
    MovieCameraFlowCamera out;
    ASSERT_TRUE(movie_camera_flow_node_update(MOVIE_CAMERA_FLOW_CAMERA, &host, &out));
    ASSERT_FLOAT_EQ(out.position.y, 2.0f, 0.0f);
    ASSERT_FLOAT_EQ(out.direction.y, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(out.ypr.z, 0.3f, 0.0f);
    ASSERT_TRUE(movie_camera_flow_node_update(MOVIE_CAMERA_FLOW_YPR, &host, &out));
    ASSERT_FLOAT_EQ(out.ypr.x, 0.1f, 0.0f);
    ASSERT_FLOAT_EQ(out.ypr.y, 0.2f, 0.0f);
    ASSERT_FLOAT_EQ(out.ypr.z, 0.3f, 0.0f);
    host.entity_is_local_player = false;
    ASSERT_FALSE(movie_camera_flow_node_update(MOVIE_CAMERA_FLOW_CAMERA, &host, &out));
    ASSERT_FALSE(movie_camera_flow_node_update(MOVIE_CAMERA_FLOW_YPR, &host, &out));
}

TEST(ypr_activate_preserves_position_and_applies_even_without_active_ports) {
    MovieCameraFlowHost host = make_host();
    MovieCameraFlowInputs inputs = make_inputs();
    MovieCameraFlowCamera out;
    movie_camera_flow_node_activate(MOVIE_CAMERA_FLOW_YPR, &host, &inputs, 1u);
    ASSERT_EQ(host.apply_count, 1u);
    ASSERT_FLOAT_EQ(host.camera.position.x, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(host.camera.position.y, 2.0f, 0.0f);
    ASSERT_FLOAT_EQ(host.camera.position.z, 3.0f, 0.0f);
    ASSERT_FLOAT_EQ(host.camera.ypr.x, 0.8f, 1e-6f);
    ASSERT_FLOAT_EQ(host.camera.ypr.y, 0.2f, 1e-6f);
    ASSERT_FLOAT_EQ(host.camera.ypr.z, 0.3f, 1e-6f);
    MovieVec3 expected = movie_camera_viewdir(host.camera.ypr);
    ASSERT_FLOAT_EQ(host.camera.direction.x, expected.x, 1e-6f);
    ASSERT_FLOAT_EQ(host.camera.direction.y, expected.y, 1e-6f);
    ASSERT_FLOAT_EQ(host.camera.direction.z, expected.z, 1e-6f);
    ASSERT_TRUE(movie_camera_flow_node_update(MOVIE_CAMERA_FLOW_YPR, &host, &out));
    ASSERT_FLOAT_EQ(out.ypr.x, host.camera.ypr.x, 0.0f);
    movie_camera_flow_node_activate(MOVIE_CAMERA_FLOW_YPR, &host, &inputs, 0u);
    ASSERT_EQ(host.apply_count, 2u);
}

TEST(non_local_activation_never_changes_either_camera) {
    MovieCameraFlowHost host = make_host();
    MovieCameraFlowInputs inputs = make_inputs();
    host.entity_is_local_player = false;
    movie_camera_flow_node_activate(MOVIE_CAMERA_FLOW_CAMERA, &host, &inputs, 15u);
    movie_camera_flow_node_activate(MOVIE_CAMERA_FLOW_YPR, &host, &inputs, 7u);
    ASSERT_EQ(host.apply_count, 0u);
    ASSERT_FLOAT_EQ(host.camera.position.x, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(host.camera.direction.y, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(host.camera.ypr.x, 0.1f, 0.0f);
}

TEST(camera_normalizes_before_the_direction_ypr_threshold) {
    MovieCameraFlowHost host = make_host();
    MovieCameraFlowInputs inputs = make_inputs();
    inputs.direction = (MovieVec3){0.00005f, 0.0f, 0.00000001f};
    movie_camera_flow_node_activate(MOVIE_CAMERA_FLOW_CAMERA, &host, &inputs, 2u);
    ASSERT_EQ(host.apply_count, 1u);
    ASSERT_FLOAT_EQ(host.camera.ypr.x, -1.57079632679f, 1e-5f);
    ASSERT_FLOAT_EQ(host.camera.direction.x, 1.0f, 1e-5f);
}

TEST(camera_active_port_is_independent_of_roll_activation) {
    MovieCameraFlowHost host = make_host();
    MovieCameraFlowInputs inputs = make_inputs();
    inputs.active = false;
    host.regularly_updated = true;
    movie_camera_flow_node_activate(MOVIE_CAMERA_FLOW_CAMERA, &host, &inputs, 8u);
    ASSERT_FALSE(host.regularly_updated);
    ASSERT_EQ(host.apply_count, 1u);
}

TEST_MAIN_BEGIN()
    RUN_TEST(initialize_follows_each_nodes_regular_update_policy);
    RUN_TEST(camera_activate_reads_only_active_ports_and_normalizes_direction);
    RUN_TEST(camera_zero_direction_preserves_camera_but_active_port_still_applies);
    RUN_TEST(update_returns_the_current_camera_outputs_only_for_the_local_entity);
    RUN_TEST(ypr_activate_preserves_position_and_applies_even_without_active_ports);
    RUN_TEST(non_local_activation_never_changes_either_camera);
    RUN_TEST(camera_normalizes_before_the_direction_ypr_threshold);
    RUN_TEST(camera_active_port_is_independent_of_roll_activation);
TEST_MAIN_END()
