$input v_texcoord0

#include <bgfx_shader.sh>
#include "post.sh"

void main()
{
    gl_FragColor = vec4(texture2D(s_ppColor, v_texcoord0).rgb, 1.0);
}
