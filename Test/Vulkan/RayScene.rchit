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
	uint id = gl_InstanceCustomIndexEXT;
	vec3 point = gl_ObjectRayOriginEXT + gl_HitTEXT * gl_ObjectRayDirectionEXT;
	vec3 normal;
	if (id == 1u) {
		normal = vec3(0.0, 1.0, 0.0);
	} else if (id == 2u || id == 3u) {
		vec3 a = abs(point);
		if (a.x >= a.y && a.x >= a.z)
			normal = vec3(sign(point.x), 0.0, 0.0);
		else if (a.y >= a.z)
			normal = vec3(0.0, sign(point.y), 0.0);
		else
			normal = vec3(0.0, 0.0, sign(point.z));
	} else if (id == 4u || id == 5u) {
		normal = normalize(point);
	} else if (id == 6u || id == 7u) {
		vec2 radial = normalize(point.xz);
		vec3 center = vec3(0.60 * radial.x, 0.0, 0.60 * radial.y);
		normal = normalize(point - center);
	} else {
		normal = vec3(0.0, 1.0, 0.0);
	}

	payload.normal = normalize(transpose(mat3(gl_WorldToObjectEXT)) * normal);
	payload.distance = gl_HitTEXT;
	payload.instanceId = id;
}
