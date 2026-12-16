#pragma once

#include <movie/movie_view.h>

/* CShake's entity properties: world position, Radius and Shake. */
typedef struct MovieEnvironmentShake {
    MovieVec3 position;
    f32 radius;
    f32 shake;
} MovieEnvironmentShake;

/* CShake::Init defaults before script properties are read. */
void movie_environment_shake_init(MovieEnvironmentShake *shake);

/* CShake::Update's strict squared-distance test, before a view is required. */
bool movie_environment_shake_in_range(const MovieEnvironmentShake *shake,
                                      MovieVec3 client_position);

/* CShake::Update: true when the client's own view receives SetViewShake. */
bool movie_environment_shake_update(const MovieEnvironmentShake *shake,
                                    MovieViewSystem *views,
                                    u32 client_entity_id,
                                    MovieVec3 client_position);
