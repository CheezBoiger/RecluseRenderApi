#version 450
layout(location = 0) in vec3 worldPosition;
layout(location = 1) in vec3 worldNormal;
layout(set = 0, binding = 0) uniform Scene
{
	vec4 model[3];
	vec4 cameraPosition;
	vec4 cameraRight;
	vec4 cameraUp;
	vec4 cameraForward;
	vec4 view; // width, height, tan(half vertical fov), reflectivity
} scene;
layout(set = 0, binding = 1) uniform textureCube environment;
layout(set = 0, binding = 2) uniform sampler environmentSampler;
layout(location = 0) out vec4 color;

void main()
{
	vec3 normal = normalize(worldNormal);
	vec3 incident = normalize(worldPosition - scene.cameraPosition.xyz);
	vec3 reflection = texture(samplerCube(environment, environmentSampler), reflect(incident, normal)).rgb;
	float reflectivity = scene.view.w;
	if (reflectivity < 1.0)
	{
		// Partially reflective checkered floor.
		ivec2 cell = ivec2(floor(worldPosition.xz));
		vec3 albedo = ((cell.x + cell.y) & 1) == 0 ? vec3(0.80) : vec3(0.15);
		reflection = mix(albedo, reflection, reflectivity);
	}
	color = vec4(reflection, 1.0);
}
