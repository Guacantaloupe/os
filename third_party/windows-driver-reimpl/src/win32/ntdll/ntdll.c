/*
 * ntdll.c - Ntdll, part 1: four pure integer functions.
 *
 * WHY THESE. Ntdll is the biggest and deepest library in scope, and almost all of it is syscall stubs and object
 * management that a model cannot verify without a kernel. But four of its exports are pure functions of their
 * arguments, with fully deterministic answers, and they are used all over the system:
 *
 *   RtlCompareMemory   index of the first differing byte, or the length if identical
 *   RtlUniform         one step of the LCG behind the "uniform" entry point
 *   RtlRandom          one step of the seed-multiplying generator behind rand()
 *   RtlComputeCrc32    the CRC-32 the kernel uses for image and file verification
 *
 * Those are exactly the kind of thing where a plausible implementation is not the same as the real one: the
 * multiplier, the shift, the XOR order and the polynomial all have to match bit for bit.
 */

typedef unsigned char  NT_BYTE;
typedef unsigned short NT_WORD;
typedef unsigned long  NT_DWORD;
typedef unsigned long long NT_SIZE;

#define NT_TRUE  1
#define NT_FALSE 0

/*
 * RtlCompareMemory returns the number of initial bytes that are EQUAL, not a comparison result and not a boolean.
 * That is the one part of its contract that is easy to misread, and the harness checks it on every length.
 */
NT_SIZE
NtRtlCompareMemory(const void* Source1, const void* Source2, NT_SIZE Length)
{
    const NT_BYTE* a = (const NT_BYTE*)Source1;
    const NT_BYTE* b = (const NT_BYTE*)Source2;
    NT_SIZE i;

    for (i = 0; i < Length; i++) {
        if (a[i] != b[i]) {
            return i;
        }
    }
    return Length;
}

/*
 * RtlUniform is an LCG over the MERSENNE PRIME 2^31 - 1, not over 2^32:
 *
 *     *Seed = (a * *Seed + c) mod (2^31 - 1)      a = 0x7FFFFFED   c = 0x7FFFFFC3
 *     return *Seed
 *
 * SOLVED, not guessed. The published descriptions pair those two constants with a mod-2^32 product, and that is
 * WRONG: it reproduces the first value and then diverges at the second. The sequence was recovered by treating
 *     s1 = 2147483587, s2 = 1020, s3 = 2147465227, s4 = 331500, s5 = 2141516587
 * as an affine recurrence and solving for (a, c) over several candidate moduli. Over 2^32 and 2^31 the solution fits
 * three steps and fails at the fourth; over 2^31-1 it fits all of them, and the recovered constants turn out to be the
 * familiar 0x7FFFFFED / 0x7FFFFFC3 - which is why the sequence LOOKS like the published one for the first few values.
 *
 * Because the state is kept below 2^31-1, the returned value IS the new seed: no masking is needed.
 */
NT_DWORD
NtRtlUniform(NT_DWORD* Seed)
{
    unsigned long long value;
    if (Seed == 0) {
        return 0;
    }
    value = (unsigned long long)0x7FFFFFEDull * (unsigned long long)*Seed + 0x7FFFFFC3ull;
    value = value % 2147483647ull;
    *Seed = (NT_DWORD)value;
    return (NT_DWORD)value;
}

/*
 * RtlRandom: THE STATE UPDATE IS REPRODUCIBLE, THE RETURN VALUE IS NOT.
 *
 * Measured, and it took a deliberate experiment to see it. The seed sequence this function leaves behind is exactly
 * the RtlUniform sequence (0 -> 2147483587 -> 1020 -> 2147465227 -> 331500 -> 2141516587), so the state update is the
 * same recurrence. But the RETURN VALUE changes from call to call with the same seed, in the same process:
 *
 *   pass 0: 696904795 3182242750 2745831596
 *   pass 1: 1752604981 1925227217 822775863      <- same seed, same process, different answers
 *   seed 12345: ret 1637298249 (state 2147261377) then ret 2154767523 (state 2147261377)
 *
 * So RtlRandom mixes in something outside the seed - a per-call counter, the cycle counter or the address space - and
 * a model CANNOT reproduce its return value, because the real function does not reproduce it either.
 *
 * The model therefore does the only defensible thing: it advances the state correctly (which IS verifiable, and is
 * what the harness compares) and returns the state itself. The return value is recorded as a GAP and is not compared.
 */
NT_DWORD
NtRtlRandom(NT_DWORD* Seed)
{
    unsigned long long value;
    if (Seed == 0) {
        return 0;
    }
    value = (unsigned long long)0x7FFFFFEDull * (unsigned long long)*Seed + 0x7FFFFFC3ull;
    value = value % 2147483647ull;
    *Seed = (NT_DWORD)value;
    return (NT_DWORD)value;
}

/* ------------------------------------------------------------------ */
/* CRC-32                                                            */
/* ------------------------------------------------------------------ */

/*
 * The reflected CRC-32 with polynomial 0xEDB88320, but with the incoming value INVERTED and the result INVERTED again.
 *
 * Measured, after the first version got 192 of 195 cases wrong. The three probes that pin it down:
 *
 *   real(init = 0)          on "123456789" = 0xCBF43926   <- the classic CRC-32 check value
 *   real(init = 0xFFFFFFFF) on "123456789" = 0xD202D277
 *   real(init = 0)          on "A"         = 0xD3D99E8B   <- the classic single-byte value
 *
 * 0x2DFD2D88 is what the plain reflected loop gives for init 0, and ~0x2DFD2D88 = 0xD202D277, which is what the real
 * function returns for init 0xFFFFFFFF. So the incoming value is complemented and the outgoing one is complemented -
 * each one alone gets the "classic" value wrong, which is why the pair had to be measured rather than assumed.
 */
NT_DWORD
NtRtlComputeCrc32(NT_DWORD PartialCrc, const void* Data, NT_DWORD Length)
{
    const NT_BYTE* p = (const NT_BYTE*)Data;
    NT_DWORD crc = ~PartialCrc;
    NT_DWORD i;
    int bit;

    for (i = 0; i < Length; i++) {
        crc ^= (NT_DWORD)p[i];
        for (bit = 0; bit < 8; bit++) {
            if ((crc & 1ul) != 0ul) {
                crc = (crc >> 1) ^ 0xEDB88320ul;
            } else {
                crc = crc >> 1;
            }
        }
    }
    return ~crc;
}
