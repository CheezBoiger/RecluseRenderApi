#version 450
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
	vec2 screen = gl_FragCoord.xy / scene.view.xy * 2.0 - 1.0;
	vec3 direction = scene.cameraForward.xyz
		+ scene.cameraRight.xyz * screen.x * scene.view.z * scene.view.x / scene.view.y
		- scene.cameraUp.xyz * screen.y * scene.view.z;
	color = vec4(texture(samplerCube(environment, environmentSampler), direction).rgb, 1.0);
}
