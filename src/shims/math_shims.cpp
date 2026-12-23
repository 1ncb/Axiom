// Axiom - Bionic libm shims (Phase 2).
//
// The x86_64 SysV floating-point ABI is the same on the guest and on Orbis,
// so almost every libm import is a direct mapping.  libc++ also declares
// overloaded math functions in the global namespace when <math.h> is included
// from C++, so each entry casts to the exact C signature rather than letting
// overload resolution pick a C++ inline.  Only functions musl does not
// provide (the GNU sincos family) need a wrapper.
#include "internal.h"

#include <math.h>

namespace axiom {
namespace shim {

namespace {

void axiom_sincos(double x, double *s, double *c)
{
    if (s) *s = sin(x);
    if (c) *c = cos(x);
}
void axiom_sincosf(float x, float *s, float *c)
{
    if (s) *s = sinf(x);
    if (c) *c = cosf(x);
}
int axiom_finitef(float x) { return isfinite(x); }

#define M_DD(n) AXIOM_SHIM(#n, static_cast<double (*)(double)>(::n))
#define M_FF(n) AXIOM_SHIM(#n, static_cast<float (*)(float)>(::n))
#define M_DDD(n) AXIOM_SHIM(#n, static_cast<double (*)(double, double)>(::n))
#define M_FFF(n) AXIOM_SHIM(#n, static_cast<float (*)(float, float)>(::n))

const Symbol kMathSymbols[] = {
    M_DD(acos), M_DD(asin), M_DD(atan), M_DD(cos), M_DD(sin), M_DD(tan),
    M_DD(cosh), M_DD(sinh), M_DD(tanh), M_DD(exp), M_DD(exp2), M_DD(expm1),
    M_DD(log), M_DD(log2), M_DD(log10), M_DD(cbrt), M_DD(erf), M_DD(round),
    M_DDD(atan2), M_DDD(pow), M_DDD(fmod), M_DDD(nextafter),

    M_FF(acosf), M_FF(asinf), M_FF(atanf), M_FF(cosf), M_FF(sinf), M_FF(tanf),
    M_FF(coshf), M_FF(sinhf), M_FF(tanhf), M_FF(expf), M_FF(exp2f),
    M_FF(logf), M_FF(log2f), M_FF(log10f), M_FF(cbrtf), M_FF(erff),
    M_FF(erfcf), M_FF(floorf), M_FF(ceilf),
    M_FFF(atan2f), M_FFF(powf), M_FFF(fmodf), M_FFF(nextafterf),
    M_FFF(hypotf), M_FFF(remainderf),

    AXIOM_SHIM("frexp", static_cast<double (*)(double, int *)>(::frexp)),
    AXIOM_SHIM("frexpf", static_cast<float (*)(float, int *)>(::frexpf)),
    AXIOM_SHIM("ldexp", static_cast<double (*)(double, int)>(::ldexp)),
    AXIOM_SHIM("ldexpf", static_cast<float (*)(float, int)>(::ldexpf)),
    AXIOM_SHIM("scalbn", static_cast<double (*)(double, int)>(::scalbn)),
    AXIOM_SHIM("modf", static_cast<double (*)(double, double *)>(::modf)),
    AXIOM_SHIM("modff", static_cast<float (*)(float, float *)>(::modff)),
    AXIOM_SHIM("remquof", static_cast<float (*)(float, float, int *)>(::remquof)),
    AXIOM_SHIM("ilogb", static_cast<int (*)(double)>(::ilogb)),
    AXIOM_SHIM("nan", static_cast<double (*)(const char *)>(::nan)),
    AXIOM_SHIM("lround", static_cast<long (*)(double)>(::lround)),
    AXIOM_SHIM("lroundf", static_cast<long (*)(float)>(::lroundf)),
    AXIOM_SHIM("llround", static_cast<long long (*)(double)>(::llround)),
    AXIOM_SHIM("llroundf", static_cast<long long (*)(float)>(::llroundf)),
    AXIOM_SHIM("llroundl", static_cast<long long (*)(long double)>(::llroundl)),
    AXIOM_SHIM("roundl", static_cast<long double (*)(long double)>(::roundl)),

    AXIOM_SHIM("finitef", axiom_finitef),
    AXIOM_SHIM("sincos", axiom_sincos),
    AXIOM_SHIM("sincosf", axiom_sincosf),
};

#undef M_DD
#undef M_FF
#undef M_DDD
#undef M_FFF

}  // namespace

const Symbol *math_symbols() { return kMathSymbols; }
size_t math_symbol_count()
{
    return sizeof(kMathSymbols) / sizeof(kMathSymbols[0]);
}

}  // namespace shim
}  // namespace axiom
