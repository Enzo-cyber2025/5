#version 330
#extension GL_ARB_draw_buffers : enable
uniform sampler2D _tex0;
uniform vec4 _tint;
uniform float _use_tex;
in vec4 cg_Color;
in vec4 cg_TexCoord0;
out vec4 cg_FragColor;
out vec4 cg_FragData1;
void main() {
  vec4 t = mix(vec4(1.0), texture(_tex0, cg_TexCoord0.xy), _use_tex);
  cg_FragColor = t * _tint * cg_Color;
  cg_FragData1 = vec4(gl_FragCoord.y / 64.0, 0.25, 0.5, 1.0);
}
