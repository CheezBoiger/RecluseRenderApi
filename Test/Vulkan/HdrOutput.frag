#version 450
// Linear Rec.709 RGB in absolute cd/m^2. Tone mapping is the caller's job.
layout(set = 0, binding = 0) uniform Input { vec4 rgbNits; vec4 outputMode; } inputValue;
layout(location = 0) out vec4 color;

vec3 pq(vec3 nits)
{
	const float m1 = 2610.0 / 16384.0, m2 = 2523.0 / 32.0;
	const float c1 = 3424.0 / 4096.0, c2 = 2413.0 / 128.0, c3 = 2392.0 / 128.0;
	vec3 p = pow(clamp(nits / 10000.0, 0.0, 1.0), vec3(m1));
	return pow((c1 + c2 * p) / (1.0 + c3 * p), vec3(m2));
}
void main()
{
	vec3 rgb = inputValue.rgbNits.rgb;
	if (inputValue.outputMode.x > 0.5)
	{
		vec3 bt2020 = vec3(dot(rgb, vec3(0.627404, 0.329283, 0.043313)),
						   dot(rgb, vec3(0.069097, 0.919540, 0.011362)),
						   dot(rgb, vec3(0.016391, 0.088013, 0.895595)));
		color = vec4(pq(bt2020), 1.0);
	}
	else
		color = vec4(rgb / 80.0, 1.0);
}
