#include <movie/movie_environment_shake.h>

void movie_environment_shake_init(MovieEnvironmentShake *shake) {
    shake->position.x = 0.0f;
    shake->position.y = 0.0f;
    shake->position.z = 0.0f;
    shake->radius = 30.0f;
    shake->shake = 0.05f;
}

bool movie_environment_shake_in_range(const MovieEnvironmentShake *shake,
                                      MovieVec3 client_position) {
    const f32 dx = client_position.x - shake->position.x;
    const f32 dy = client_position.y - shake->position.y;
    const f32 dz = client_position.z - shake->position.z;
    const f32 dist2 = dx * dx + dy * dy + dz * dz;
    const f32 max_range = shake->radius * shake->radius;
    return dist2 < max_range;
}

bool movie_environment_shake_update(const MovieEnvironmentShake *shake,
                                    MovieViewSystem *views,
                                    u32 client_entity_id,
                                    MovieVec3 client_position) {
    const f32 dx = client_position.x - shake->position.x;
    const f32 dy = client_position.y - shake->position.y;
    const f32 dz = client_position.z - shake->position.z;
    const f32 dist2 = dx * dx + dy * dy + dz * dz;
    const f32 max_range = shake->radius * shake->radius;
    if (!movie_environment_shake_in_range(shake, client_position)) return false;
    for (u32 i = 0u; i < views->view_count; ++i) {
        MovieView *view = &views->views[i];
        if (view->entity_id != client_entity_id) continue;
        const f32 strength = (1.0f - dist2 / max_range) * 0.5f;
        const MovieVec3 angle = {0.0f, 0.0f, 0.0f};
        const MovieVec3 shift = {shake->shake * strength, 0.0f, shake->shake * strength};
        movie_view_set_view_shake(views, view->id, angle, shift, 0.1f, 0.0225f, 1.5f, 1,
                                  true, false, false);
        return true;
    }
    return false;
}
