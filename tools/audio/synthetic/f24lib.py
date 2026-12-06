from fractions import Fraction as F
def r24(x):
    """Round an exact rational to the nearest value with a 24-bit mantissa (ties to even)."""
    x = F(x)
    if x == 0: return x
    s = -1 if x < 0 else 1
    a = abs(x)
    e = a.numerator.bit_length() - a.denominator.bit_length()
    if F(2) ** e > a: e -= 1
    # a in [2^e, 2^(e+1)); ulp = 2^(e-23)
    ulp = F(2) ** (e - 23)
    q = a / ulp
    n = q.numerator // q.denominator
    rem = q - n
    if rem > F(1, 2) or (rem == F(1, 2) and n % 2 == 1): n += 1
    return s * n * ulp

def rint(x):
    x = F(x)
    n = x.numerator // x.denominator
    rem = x - n
    if rem > F(1, 2) or (rem == F(1, 2) and n % 2 == 1): n += 1
    return n

