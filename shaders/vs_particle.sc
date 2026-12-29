$input a_position
$output v_color0, v_texcoord0

// GPU particle system: every particle's state follows in closed form from its
// age, so nothing but a handful of uniforms changes per frame.
//
// a_position = (corner x, corner y in [-1, 1], pool slot). The pool is a ring:
// emission number k lives in slot k mod N, so the slot's current particle was
// emitted `back` emissions ago.
//
// The model transform is the emitter's East-North-Up frame (relative to the
// eye); all vectors below are in that frame.

#include <bgfx_shader.sh>

uniform vec4 u_partTime;    // x pool size N, y (k now) mod N, z fraction into the current emission, w live count
uniform vec4 u_partEmit;    // x rate, y min life, z max life, w (k now) mod 65536
uniform vec4 u_partShape;   // x min speed, y max speed, z cos(cone half angle), w seed
uniform vec4 u_partSize;    // x start size, y end size, z softness
uniform vec4 u_partGravity; // xyz acceleration
uniform vec4 u_partWind;    // xyz drift
uniform vec4 u_partBox;     // xyz half extent of the spawn box
uniform vec4 u_partAxis;    // xyz emission axis (unit)
uniform vec4 u_partVel;     // xyz emitter velocity (particles are left behind)
uniform vec4 u_partColor0;  // colour at birth
uniform vec4 u_partColor1;  // colour at death

float hash11(float p)
{
    p = fract(p * 0.1031);
    p *= p + 33.33;
    p *= p + p;
    return fract(p);
}

void main()
{
    float slot = a_position.z;
    float N    = u_partTime.x;

    float back = u_partTime.y - slot;
    back += step(back, -0.5) * N; // wrap into [0, N)

    float rate = u_partEmit.x;
    float age  = (back + u_partTime.z) / max(rate, 1e-6);

    float k = u_partEmit.w - back;
    k += step(k, -0.5) * 65536.0;
    float seed = u_partShape.w;
    float life = mix(u_partEmit.y, u_partEmit.z, hash11(k * 0.37 + seed * 0.618 + 1.0));

    float alive = step(back + 0.5, u_partTime.w) * step(age, life) * step(1e-6, rate);
    float t01   = clamp(age / max(life, 1e-4), 0.0, 1.0);

    float h2 = hash11(k * 0.37 + seed * 0.618 + 11.7);
    float h3 = hash11(k * 0.37 + seed * 0.618 + 23.1);
    float h4 = hash11(k * 0.37 + seed * 0.618 + 37.3);
    float h5 = hash11(k * 0.37 + seed * 0.618 + 51.9);
    float h6 = hash11(k * 0.37 + seed * 0.618 + 67.7);
    float h7 = hash11(k * 0.37 + seed * 0.618 + 83.3);

    vec3 spawn = (vec3(h2, h3, h4) * 2.0 - 1.0) * u_partBox.xyz;

    // Direction: uniform inside a cone around the axis.
    vec3 axis   = u_partAxis.xyz;
    vec3 helper = abs(axis.z) < 0.99 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
    vec3 u      = normalize(cross(helper, axis));
    vec3 v      = cross(axis, u);
    float cosT  = mix(u_partShape.z, 1.0, h5);
    float sinT  = sqrt(max(1.0 - cosT * cosT, 0.0));
    float phi   = 6.2831853 * h6;
    vec3 dir    = axis * cosT + (u * cos(phi) + v * sin(phi)) * sinT;
    float speed = mix(u_partShape.x, u_partShape.y, h7);

    vec3 pos = spawn + dir * speed * age + 0.5 * u_partGravity.xyz * age * age
             + (u_partWind.xyz - u_partVel.xyz) * age;

    vec3 vp = mul(u_modelView, vec4(pos, 1.0)).xyz;
    float size = mix(u_partSize.x, u_partSize.y, t01);
    vp.xy += a_position.xy * size * 0.5;

    vec4 clip = mul(u_proj, vec4(vp, 1.0));
    gl_Position = alive > 0.5 ? clip : vec4(0.0, 0.0, 2.0, 1.0);
    v_color0    = mix(u_partColor0, u_partColor1, t01);
    v_texcoord0 = a_position.xy;
}
