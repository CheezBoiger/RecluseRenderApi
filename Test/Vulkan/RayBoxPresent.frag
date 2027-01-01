#version 450
layout(set = 0, binding = 0) uniform texture2D sourceImage;
layout(set = 0, binding = 1) uniform sampler sourceSampler;
layout(location = 0) out vec4 color;
void main()
{
	color = texelFetch(sampler2D(sourceImage, sourceSampler), ivec2(gl_FragCoord.xy), 0);
}
