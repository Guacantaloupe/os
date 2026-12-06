/*
 * d2d1.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 13, forwarders 0, EAT slots 13, ordinal-only 0
 */

typedef struct _D2D1_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} D2D1_EXPORT;

const char* const g_D2D1_ModuleName = "d2d1.dll";
const int g_D2D1_NamedCount = 13;
const int g_D2D1_SlotCount = 13;

const D2D1_EXPORT g_D2D1_Exports[] = {
    { "D2D1ComputeMaximumScaleFactor", 0 },
    { "D2D1ConvertColorSpace", 0 },
    { "D2D1CreateDevice", 0 },
    { "D2D1CreateDeviceContext", 0 },
    { "D2D1CreateFactory", 0 },
    { "D2D1GetGradientMeshInteriorPointsFromCoonsPatch", 0 },
    { "D2D1InvertMatrix", 0 },
    { "D2D1IsMatrixInvertible", 0 },
    { "D2D1MakeRotateMatrix", 0 },
    { "D2D1MakeSkewMatrix", 0 },
    { "D2D1SinCos", 0 },
    { "D2D1Tan", 0 },
    { "D2D1Vec3Length", 0 },
};

const int g_D2D1_ExportCount = 13;

/* ================================================================== */
/* d2d1.dll - the pure-math exports, measured.                         */
/*                                                                     */
/* MEASURED:                                                           */
/*   D2D1Vec3Length(3,4,0) = 5     (1,2,2) = 3                        */
/*   D2D1SinCos(0) = (0, 1)        (pi/2) = (1, -4.37113883e-08)      */
/*   D2D1Tan(0) = 0                (pi/4) = 1                          */
/*   D2D1MakeRotateMatrix(0) = [1 0 -0 1 0 0]                          */
/*   D2D1MakeRotateMatrix(1.5707964) = [0.999624193 0.0274121333 ...]  */
/*      i.e. the ANGLE IS IN DEGREES while D2D1SinCos takes RADIANS -   */
/*      the same numeric argument means something different in the two. */
/*   D2D1IsMatrixInvertible(identity)=1  (zero)=0                       */
/*   D2D1InvertMatrix(identity)=1        (zero)=0                       */
/*   D2D1ComputeMaximumScaleFactor(identity)=1   (scale 2,3)=3          */
/* ================================================================== */
#include <math.h>

#define D2D_PI 3.14159265358979323846

float
DxVec3Length(float X, float Y, float Z)
{
    return (float)sqrt((double)X * X + (double)Y * Y + (double)Z * Z);
}

void
DxSinCos(float AngleRadians, float* SinOut, float* CosOut)
{
    if (SinOut != 0) { *SinOut = (float)sin((double)AngleRadians); }
    if (CosOut != 0) { *CosOut = (float)cos((double)AngleRadians); }
}

float
DxTan(float AngleRadians)
{
    return (float)tan((double)AngleRadians);
}

/* angle is in DEGREES here - see the measurement note above */
void
DxMakeRotateMatrix(float AngleDegrees, float Cx, float Cy,
                   float* M11, float* M12, float* M21, float* M22, float* Dx, float* Dy)
{
    double a = (double)AngleDegrees * D2D_PI / 180.0;
    double s = sin(a);
    double c = cos(a);
    if (M11 != 0) { *M11 = (float)c; }
    if (M12 != 0) { *M12 = (float)s; }
    if (M21 != 0) { *M21 = (float)-s; }
    if (M22 != 0) { *M22 = (float)c; }
    if (Dx != 0) { *Dx = (float)((double)Cx - ((double)Cx * c - (double)Cy * s)); }
    if (Dy != 0) { *Dy = (float)((double)Cy - ((double)Cx * s + (double)Cy * c)); }
}

int
DxIsMatrixInvertible(float M11, float M12, float M21, float M22)
{
    double det = (double)M11 * M22 - (double)M12 * M21;
    return (det != 0.0) ? 1 : 0;
}

/* Returns 1 on success, 0 when the matrix is not invertible. */
int
DxInvertMatrix(float* M11, float* M12, float* M21, float* M22, float* Dx, float* Dy)
{
    double a = *M11, b = *M12, c = *M21, d = *M22;
    double dx = *Dx, dy = *Dy;
    double det = a * d - b * c;
    double ia, ib, ic, id;
    if (det == 0.0) {
        return 0;
    }
    ia = d / det;
    ib = -b / det;
    ic = -c / det;
    id = a / det;
    *M11 = (float)ia;
    *M12 = (float)ib;
    *M21 = (float)ic;
    *M22 = (float)id;
    *Dx = (float)(-(dx * ia + dy * ic));
    *Dy = (float)(-(dx * ib + dy * id));
    return 1;
}

float
DxComputeMaximumScaleFactor(float M11, float M12, float M21, float M22)
{
    /* the largest singular value of the 2x2 linear part */
    double a = M11, b = M12, c = M21, d = M22;
    double e = (a + d) * 0.5, f = (a - d) * 0.5;
    double g = (c + b) * 0.5, h = (c - b) * 0.5;
    double q = sqrt(e * e + h * h);
    double r = sqrt(f * f + g * g);
    return (float)(q + r);
}

/* ================================================================== */
/* d2d1, part 2: skew matrix and the Coons patch interior points.      */
/*                                                                     */
/* MEASURED:                                                           */
/*   D2D1MakeSkewMatrix(0,0,centre)  = [1 0 0 1 0 0]                   */
/*   D2D1MakeSkewMatrix(45,0,centre) = [1 0 1 1 0 0]   (m21 = tan 45)  */
/*   D2D1MakeSkewMatrix(0,45,centre) = [1 1 0 1 0 0]   (m12 = tan 45)  */
/*   so the skew angles are in DEGREES too, and the two axes write      */
/*   DIFFERENT matrix entries (m21 for x, m12 for y).                   */
/*                                                                     */
/* D2D1GetGradientMeshInteriorPointsFromCoonsPatch:                     */
/*   MEASURED to be LINEAR in its twelve control points (f(0)=0 and     */
/*   f(a+b)=f(a)+f(b) to float precision), and the linear operator was  */
/*   EXTRACTED by probing each of the 24 coordinate directions. Every    */
/*   weight is an integer over 81 and each row sums to 81, so a constant */
/*   patch maps to itself.                                              */
/* ================================================================== */

void
DxMakeSkewMatrix(float AngleXDegrees, float AngleYDegrees, float Cx, float Cy,
                 float* M11, float* M12, float* M21, float* M22, float* Dx, float* Dy)
{
    double ax = (double)AngleXDegrees * D2D_PI / 180.0;
    double ay = (double)AngleYDegrees * D2D_PI / 180.0;
    double tx = tan(ax);
    double ty = tan(ay);
    if (M11 != 0) { *M11 = 1.0f; }
    if (M12 != 0) { *M12 = (float)ty; }   /* MEASURED: the Y angle writes m12 */
    if (M21 != 0) { *M21 = (float)tx; }   /* MEASURED: the X angle writes m21 */
    if (M22 != 0) { *M22 = 1.0f; }
    if (Dx != 0) { *Dx = (float)((double)Cx - ((double)Cx + (double)Cy * tx)); }
    if (Dy != 0) { *Dy = (float)((double)Cy - ((double)Cx * ty + (double)Cy)); }
}

/* The extracted operator: four interior points, each a linear combination of the twelve control
 * points with these integer weights, all divided by 81. Measured, not guessed. */
static const int DxCoonsW[4][12] = {
    { -4, 24, 12, -8, 12,  6, -7,  6, 12, -8, 12, 24 },
    { -8, 12, 24, -4, 24, 12, -8, 12,  6, -7,  6, 12 },
    { -8, 12,  6, -7,  6, 12, -8, 12, 24, -4, 24, 12 },
    { -7,  6, 12, -8, 12, 24, -4, 24, 12, -8, 12,  6 }
};

/* In: Px[12], Py[12]. Out: Ox[4], Oy[4]. */
void
DxCoonsInterior(const float* Px, const float* Py, float* Ox, float* Oy)
{
    int k, i;
    for (k = 0; k < 4; k++) {
        double sx = 0.0, sy = 0.0;
        for (i = 0; i < 12; i++) {
            sx += (double)DxCoonsW[k][i] * (double)Px[i];
            sy += (double)DxCoonsW[k][i] * (double)Py[i];
        }
        Ox[k] = (float)(sx / 81.0);
        Oy[k] = (float)(sy / 81.0);
    }
}
