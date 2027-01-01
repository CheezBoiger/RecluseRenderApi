#version 460
#extension GL_EXT_ray_tracing : require

struct Payload {
	vec3 normal;
	float distance;
	uint instanceId;
};
layout(location = 0) rayPayloadInEXT Payload payload;

void main()
{
	vec3 normal = vec3(0.0, 1.0, 0.0);
	if (gl_InstanceCustomIndexEXT == 2) {
		// Smooth torus normal; the major radius matches the test mesh.
		vec3 point = gl_ObjectRayOriginEXT + gl_HitTEXT * gl_ObjectRayDirectionEXT;
		vec2 radial = normalize(point.xz);
		normal = normalize(point - vec3(1.2 * radial.x, 0.0, 1.2 * radial.y));
	}
	payload.normal = normalize(transpose(mat3(gl_WorldToObjectEXT)) * normal);
	payload.distance = gl_HitTEXT;
	payload.instanceId = gl_InstanceCustomIndexEXT;
}
