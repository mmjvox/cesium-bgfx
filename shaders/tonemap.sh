#ifndef TONEMAP_SH
#define TONEMAP_SH

// Tone mappers of the post-processing chain, and their inverses (used to write
// display-referred colours into the HDR buffer so they come out unchanged).
//   id 0 none, 1 Reinhard, 2 ACES (Narkowicz), 3 Filmic (Hejl-Burgess-Dawson)
// Filmic already includes the display gamma; the others return linear light.

vec3 toneMapAces(vec3 x)
{
    return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}

vec3 toneMapFilmic(vec3 c)
{
    vec3 x = max(vec3_splat(0.0), c - 0.004);
    return (x * (6.2 * x + 0.5)) / (x * (6.2 * x + 1.7) + 0.06);
}

// Returns display colour (gamma applied).
vec3 toneMapToDisplay(vec3 c, float id, float gamma)
{
    if (id > 2.5)
    {
        return toneMapFilmic(c);
    }
    vec3 lin = c;
    if (id > 1.5)
    {
        lin = toneMapAces(c);
    }
    else if (id > 0.5)
    {
        lin = c / (1.0 + c);
    }
    else
    {
        lin = clamp(c, 0.0, 1.0);
    }
    return pow(max(lin, vec3_splat(0.0)), vec3_splat(1.0 / max(gamma, 0.1)));
}

// The linear (pre-tone-mapping) light that tone-maps to `display`.
vec3 inverseToneMapFromDisplay(vec3 display, float id, float gamma)
{
    vec3 y = clamp(display, 0.0, 0.985);
    if (id > 2.5)
    {
        vec3 a = 6.2 * y - 6.2;
        vec3 b = 1.7 * y - 0.5;
        vec3 disc = max(b * b - 4.0 * a * (0.06 * y), vec3_splat(0.0));
        return (-b - sqrt(disc)) / (2.0 * a) + 0.004;
    }
    vec3 lin = pow(y, vec3_splat(max(gamma, 0.1)));
    if (id > 1.5)
    {
        vec3 a = 2.43 * lin - 2.51;
        vec3 b = 0.59 * lin - 0.03;
        vec3 disc = max(b * b - 4.0 * a * (0.14 * lin), vec3_splat(0.0));
        return (-b - sqrt(disc)) / (2.0 * a);
    }
    if (id > 0.5)
    {
        return lin / (1.0 - lin);
    }
    return lin;
}

#endif
