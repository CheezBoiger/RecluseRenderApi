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
	payload.instanceId = 0u;
}
