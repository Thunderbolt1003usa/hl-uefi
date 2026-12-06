#include <math.h>

#pragma function(fmodf, floorf)
float fmodf(float a, float b) { return (float)fmod(a, b); }
float floorf(float value) { return (float)floor(value); }

double round(double value)
{
    return value < 0.0 ? -floor(0.5 - value) : floor(value + 0.5);
}
