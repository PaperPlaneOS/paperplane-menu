#version 450
// SPDX-License-Identifier: GPL-3.0-or-later
// PaperPlane: sharp pixels at any scale. Each source pixel is drawn at the largest whole scale that fits, and only the
// rest of the way to the next one is blended, by the bilinear filter.
layout(std140, set = 0, binding = 0) uniform UBO { mat4 MVP; vec4 SourceSize; vec4 OutputSize; } global;
#pragma stage vertex
layout(location = 0) in vec4 Position;
layout(location = 1) in vec2 TexCoord;
layout(location = 0) out vec2 vTexel;
layout(location = 1) flat out vec2 vScale;
void main()
{
	gl_Position = global.MVP * Position;
	vTexel = TexCoord * global.SourceSize.xy;
	vScale = max(floor(global.OutputSize.xy * global.SourceSize.zw), vec2(1.0));
}
#pragma stage fragment
layout(location = 0) in vec2 vTexel;
layout(location = 1) flat in vec2 vScale;
layout(location = 0) out vec4 FragColor;
layout(set = 0, binding = 2) uniform sampler2D Source;
void main()
{
	vec2 whole = floor(vTexel);
	vec2 from_centre = vTexel - whole - 0.5;
	vec2 flat_part = 0.5 - 0.5 / vScale;
	vec2 blend = (from_centre - clamp(from_centre, -flat_part, flat_part)) * vScale + 0.5;
	FragColor = vec4(texture(Source, (whole + blend) * global.SourceSize.zw).rgb, 1.0);
}
