/*
 * xmllite.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 6, forwarders 0, EAT slots 6, ordinal-only 0
 */

typedef struct _XMLLITE_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} XMLLITE_EXPORT;

const char* const g_XMLLITE_ModuleName = "xmllite.dll";
const int g_XMLLITE_NamedCount = 6;
const int g_XMLLITE_SlotCount = 6;

const XMLLITE_EXPORT g_XMLLITE_Exports[] = {
    { "CreateXmlReader", 0 },
    { "CreateXmlReaderInputWithEncodingCodePage", 0 },
    { "CreateXmlReaderInputWithEncodingName", 0 },
    { "CreateXmlWriter", 0 },
    { "CreateXmlWriterOutputWithEncodingCodePage", 0 },
    { "CreateXmlWriterOutputWithEncodingName", 0 },
};

const int g_XMLLITE_ExportCount = 6;

/* ================================================================== */
/* Part 2: measured behaviour (see analysis/win32/xmllite_analysis.md) */
/*                                                                     */
/* Six exports. Everything below was measured by calling the shipping  */
/* xmllite.dll, one call per process, with LastError poisoned 0xDEAD.  */
/* ================================================================== */

/* IID kinds, as measured. The reader accepts IUnknown and IXmlReader; the writer accepts
 * IUnknown, IXmlWriter and IXmlWriterLite. Everything else returns E_NOINTERFACE 0x80004002.
 * MEASURED asymmetry: an object obtained as IXmlWriter rejects IXmlWriterLite in QI and vice
 * versa - they are different classes, not different views of one object. */
#define XL_IID_UNKNOWN      0
#define XL_IID_READER       1
#define XL_IID_RESOLVER     2
#define XL_IID_WRITER       3
#define XL_IID_WRITERLITE   4
#define XL_IID_DISPATCH     5
#define XL_IID_ZERO         6

int
XlReaderAcceptsIid(unsigned int IidKind)
{
    if (IidKind == XL_IID_UNKNOWN || IidKind == XL_IID_READER) {
        return 1;
    }
    return 0;
}

int
XlWriterAcceptsIid(unsigned int IidKind)
{
    if (IidKind == XL_IID_UNKNOWN || IidKind == XL_IID_WRITER || IidKind == XL_IID_WRITERLITE) {
        return 1;
    }
    return 0;
}

/* MEASURED argument validation, identical for all six creators:
 *   NULL out pointer            -> 0x80070057 (E_INVALIDARG)
 *   NULL input/output stream    -> 0x80070057
 *   NULL encoding-name argument -> S_OK (treated as "auto-detect")
 * A NULL REFIID is NOT modelled: the real function crashes with 0xC0000005, and a model must
 * not emulate an access violation. */
unsigned long
XlCreateArgumentError(int NullOut, int NullStream)
{
    if (NullOut) {
        return 0x80070057ul;
    }
    if (NullStream) {
        return 0x80070057ul;
    }
    return 0;
}

/* ================================================================== */
/* Part 3: a small XML tokeniser, so the node stream of a well-formed   */
/* document can be compared node by node with the real reader.          */
/*                                                                     */
/* Node type values are the XmlNodeType enum the reader returns:        */
/*   1 Element, 2 Attribute, 3 Text, 4 CDATA, 7 PI, 8 Comment,          */
/*   13 Whitespace, 15 EndElement, 17 XmlDeclaration.                   */
/*                                                                     */
/* MEASURED sequencing rules this reproduces (see xmllite_analysis.md): */
/*   - an Element reports depth D, and its attributes report depth D+1; */
/*   - after an Element the depth becomes D+1;                          */
/*   - Text reports the current depth;                                  */
/*   - an EndElement reports the depth BEFORE it is decremented.        */
/*                                                                     */
/* GAP: no namespaces, no entities, no DTD, no encoding detection, and  */
/* no error recovery - only well-formed ASCII documents.                */
/* ================================================================== */

typedef struct XL_NODE {
    int Type;
    int Depth;
    char Name[64];
} XL_NODE;

static int XlIsNameChar(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
        || c == '_' || c == '-' || c == '.' || c == ':';
}

unsigned int
XlTokenize(const char* Xml, unsigned long Len, XL_NODE* Out, unsigned int MaxOut)
{
    unsigned long i = 0;
    int depth = 0;
    unsigned int n = 0;

    if (Xml == 0 || Out == 0) {
        return 0;
    }
    while (i < Len) {
        if (Xml[i] != '<') {
            /* text run up to the next '<' */
            unsigned long start = i;
            unsigned long k;
            while (i < Len && Xml[i] != '<') { i++; }
            k = i - start;
            if (k > 0 && n < MaxOut) {
                Out[n].Type = 3;             /* Text */
                Out[n].Depth = depth;
                {
                    unsigned long c = 0;
                    while (c < k && c < 63) { Out[n].Name[c] = Xml[start + c]; c++; }
                    Out[n].Name[c] = 0;
                }
                n++;
            }
            continue;
        }
        if (i + 3 < Len && Xml[i + 1] == '!' && Xml[i + 2] == '-' && Xml[i + 3] == '-') {
            unsigned long start = i + 4;
            unsigned long k;
            i += 4;
            while (i + 2 < Len && !(Xml[i] == '-' && Xml[i + 1] == '-' && Xml[i + 2] == '>')) { i++; }
            k = i - start;
            if (n < MaxOut) {
                Out[n].Type = 8;             /* Comment */
                Out[n].Depth = depth;
                {
                    unsigned long c = 0;
                    while (c < k && c < 63) { Out[n].Name[c] = Xml[start + c]; c++; }
                    Out[n].Name[c] = 0;
                }
                n++;
            }
            i += 3;
            continue;
        }
        if (i + 1 < Len && Xml[i + 1] == '?') {
            unsigned long start = i + 2;
            unsigned long k;
            i += 2;
            while (i + 1 < Len && !(Xml[i] == '?' && Xml[i + 1] == '>')) { i++; }
            k = i - start;
            /* the target is the first token; the value is the rest */
            if (n < MaxOut) {
                unsigned long c = 0;
                Out[n].Type = 7;             /* PI */
                Out[n].Depth = depth;
                while (c < k && c < 63 && Xml[start + c] != ' ') { Out[n].Name[c] = Xml[start + c]; c++; }
                Out[n].Name[c] = 0;
                n++;
            }
            i += 2;
            continue;
        }
        if (i + 1 < Len && Xml[i + 1] == '/') {
            /* end tag */
            i += 2;
            depth--;
            if (depth < 0) { depth = 0; }
            if (n < MaxOut) {
                unsigned long c = 0;
                Out[n].Type = 15;            /* EndElement */
                Out[n].Depth = depth + 1;    /* MEASURED: reported before the decrement */
                while (i < Len && XlIsNameChar(Xml[i]) && c < 63) { Out[n].Name[c++] = Xml[i++]; }
                Out[n].Name[c] = 0;
                n++;
            }
            while (i < Len && Xml[i] != '>') { i++; }
            i++;
            continue;
        }
        /* start tag */
        i++;
        if (n < MaxOut) {
            unsigned long c = 0;
            Out[n].Type = 1;                 /* Element */
            Out[n].Depth = depth;
            while (i < Len && XlIsNameChar(Xml[i]) && c < 63) { Out[n].Name[c++] = Xml[i++]; }
            Out[n].Name[c] = 0;
            n++;
        }
        /* attributes */
        for (;;) {
            while (i < Len && (Xml[i] == ' ' || Xml[i] == '\t' || Xml[i] == '\r' || Xml[i] == '\n')) { i++; }
            if (i >= Len || Xml[i] == '>' || Xml[i] == '/') { break; }
            if (n < MaxOut) {
                unsigned long c = 0;
                Out[n].Type = 2;             /* Attribute */
                Out[n].Depth = depth + 1;    /* MEASURED: element depth + 1 */
                while (i < Len && XlIsNameChar(Xml[i]) && c < 63) { Out[n].Name[c++] = Xml[i++]; }
                Out[n].Name[c] = 0;
                n++;
            }
            while (i < Len && Xml[i] != '=' && Xml[i] != '>' && Xml[i] != '/') { i++; }
            if (i < Len && Xml[i] == '=') {
                i++;
                if (i < Len && Xml[i] == '"') {
                    i++;
                    while (i < Len && Xml[i] != '"') { i++; }
                    if (i < Len) { i++; }
                } else if (i < Len && Xml[i] == '\'') {
                    i++;
                    while (i < Len && Xml[i] != '\'') { i++; }
                    if (i < Len) { i++; }
                }
            }
        }
        depth++;
        if (i < Len && Xml[i] == '/') {
            /* empty element: <a/> emits no EndElement, depth goes back */
            depth--;
            i++;
            while (i < Len && Xml[i] != '>') { i++; }
            i++;
            continue;
        }
        while (i < Len && Xml[i] != '>') { i++; }
        i++;
    }
    return n;
}

/* ================================================================== */
/* Part 4: error detection, so the well-known xmllite failure codes    */
/* can be compared instead of merely recorded.                          */
/*                                                                     */
/* Only three of the 14 measured codes are modelled, and each comes     */
/* from real detection rather than a lookup of the test input:          */
/*   0xC00CEE3B  mismatched end tag                                     */
/*   0xC00CEE01  unexpected end of input (an element was never closed)  */
/*   0xC00CEE47  undefined entity reference                             */
/* GAP: the other 11 codes are not modelled; they need rules this       */
/* tokeniser does not implement (quoted attributes, CDATA, DTD, ...).   */
/* ================================================================== */

static int XlStrEq(const char* a, const char* b)
{
    while (*a != 0 && *a == *b) { a++; b++; }
    return *a == *b;
}

static void XlStrCopy(char* dst, unsigned long cap, const char* src)
{
    unsigned long i = 0;
    while (src[i] != 0 && i + 1 < cap) { dst[i] = src[i]; i++; }
    dst[i] = 0;
}
static int XlIsNameStart(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == ':';
}

/* MEASURED codes modelled here (all with real detection, not a lookup of the test input):
 *   0xC00CEE3B  mismatched end tag
 *   0xC00CEE01  unexpected end of input
 *   0xC00CEE47  undefined entity
 *   0xC00CEE3C  duplicate attribute name
 *   0xC00CEE2F  unterminated comment
 *   0xC00CEE2E  unterminated CDATA section
 *   0xC00CEE61  illegal name (an element whose name does not start with a name-start character) */
/* MEASURED codes modelled, all by real detection:
 *   0xC00CEE3A  no element at all (empty, or only whitespace)
 *   0xC00CEE2D  non-whitespace text outside any element
 *   0xC00CEE01  unexpected end of input
 *   0xC00CEE3B  mismatched end tag
 *   0xC00CEE47  undefined entity reference
 *   0xC00CEE2C  bare '&' (no ';' at all)
 *   0xC00CEE3C  duplicate attribute
 *   0xC00CEE24  attribute whose value is not quoted
 *   0xC00CEE25  attribute with no value at all
 *   0xC00CEE23  characters after the end-tag name
 *   0xC00CEE2F  unterminated comment
 *   0xC00CEE2E  unterminated CDATA
 *   0xC00CEE4A  unterminated processing instruction
 *   0xC00CEE4F  DOCTYPE while DtdProcessing is prohibited (the default)
 *   0xC00CEE61  illegal name
 * GAP: the rest of the measured set is not modelled. */
static int XlEntityKind(const char* p, unsigned long remain)
{
    unsigned long i = 0;
    while (i < remain && p[i] != 0 && p[i] != ';') { i++; }
    if (i >= remain || p[i] != ';') { return 1; }              /* bare '&'  -> 2C */
    if (i == 3 && p[0] == 'a' && p[1] == 'm' && p[2] == 'p') { return 0; }
    if (i == 2 && p[0] == 'l' && p[1] == 't') { return 0; }
    if (i == 2 && p[0] == 'g' && p[1] == 't') { return 0; }
    if (i == 4 && p[0] == 'q' && p[1] == 'u' && p[2] == 'o' && p[3] == 't') { return 0; }
    if (i == 4 && p[0] == 'a' && p[1] == 'p' && p[2] == 'o' && p[3] == 's') { return 0; }
    if (i >= 2 && p[0] == '#') { return 0; }
    return 2;                                                   /* unknown  -> 47 */
}

static int XlSpace(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

unsigned long
XlValidate(const char* Xml, unsigned long Len)
{
    char stack[32][64];
    int depth = 0;
    int sawElement = 0;
    unsigned long i = 0;

    if (Xml == 0) {
        return 0x80070057ul;
    }
    while (i < Len) {
        if (Xml[i] == '&') {
            int kind = XlEntityKind(Xml + i + 1, Len - i - 1);
            if (kind == 1) { return 0xC00CEE2Cul; }
            if (kind == 2) { return 0xC00CEE47ul; }
            i++;
            continue;
        }
        if (Xml[i] != '<') {
            unsigned long k = i;
            int nonWs = 0;
            /* the run must STOP at '&' so the entity check in the outer loop sees it -
             * swallowing it here made "<r>a & b</r>" parse cleanly instead of reporting 2C. */
            while (k < Len && Xml[k] != '<' && Xml[k] != '&') {
                if (!XlSpace(Xml[k])) { nonWs = 1; }
                k++;
            }
            if (depth == 0 && nonWs) { return 0xC00CEE2Dul; }
            i = k;
            continue;
        }
        if (i + 3 < Len && Xml[i + 1] == '!' && Xml[i + 2] == '-' && Xml[i + 3] == '-') {
            unsigned long j = i + 4;
            int closed = 0;
            while (j + 2 < Len) {
                if (Xml[j] == '-' && Xml[j + 1] == '-' && Xml[j + 2] == '>') { closed = 1; j += 3; break; }
                j++;
            }
            if (!closed) { return 0xC00CEE2Ful; }
            i = j;
            continue;
        }
        if (i + 8 < Len && Xml[i + 1] == '!' && Xml[i + 2] == '[' &&
            Xml[i + 3] == 'C' && Xml[i + 4] == 'D' && Xml[i + 5] == 'A' &&
            Xml[i + 6] == 'T' && Xml[i + 7] == 'A' && Xml[i + 8] == '[') {
            unsigned long j = i + 9;
            int closed = 0;
            while (j + 2 < Len) {
                if (Xml[j] == ']' && Xml[j + 1] == ']' && Xml[j + 2] == '>') { closed = 1; j += 3; break; }
                j++;
            }
            if (!closed) { return 0xC00CEE2Eul; }
            i = j;
            continue;
        }
        if (i + 8 < Len && Xml[i + 1] == '!' && Xml[i + 2] == 'D' && Xml[i + 3] == 'O' &&
            Xml[i + 4] == 'C' && Xml[i + 5] == 'T' && Xml[i + 6] == 'Y' &&
            Xml[i + 7] == 'P' && Xml[i + 8] == 'E') {
            return 0xC00CEE4Ful;                       /* DTD prohibited by default */
        }
        if (i + 1 < Len && Xml[i + 1] == '!') {
            while (i < Len && Xml[i] != '>') { i++; }
            i++;
            continue;
        }
        if (i + 1 < Len && Xml[i + 1] == '?') {
            unsigned long j = i + 2;
            int closed = 0;
            while (j + 1 < Len) {
                if (Xml[j] == '?' && Xml[j + 1] == '>') { closed = 1; j += 2; break; }
                j++;
            }
            if (!closed) { return 0xC00CEE4Aul; }
            i = j;
            continue;
        }
        if (i + 1 < Len && Xml[i + 1] == '/') {
            char name[64];
            unsigned long c = 0;
            i += 2;
            while (i < Len && XlIsNameChar(Xml[i]) && c < 63) { name[c++] = Xml[i++]; }
            name[c] = 0;
            if (c == 0) { return 0xC00CEE61ul; }
            if (depth == 0 || !XlStrEq(name, stack[depth - 1])) { return 0xC00CEE3Bul; }
            depth--;
            while (i < Len && XlSpace(Xml[i])) { i++; }
            if (i < Len && Xml[i] != '>') { return 0xC00CEE23ul; }
            i++;
            continue;
        }
        {
            char name[64];
            unsigned long c = 0;
            int empty = 0;
            char attrs[16][64];
            int nattrs = 0;
            i++;
            if (i >= Len || !XlIsNameStart(Xml[i])) { return 0xC00CEE61ul; }
            while (i < Len && XlIsNameChar(Xml[i]) && c < 63) { name[c++] = Xml[i++]; }
            name[c] = 0;
            sawElement = 1;
            for (;;) {
                while (i < Len && XlSpace(Xml[i])) { i++; }
                if (i >= Len) { return 0xC00CEE01ul; }
                if (Xml[i] == '>') { i++; break; }
                if (Xml[i] == '/' && i + 1 < Len && Xml[i + 1] == '>') { empty = 1; i += 2; break; }
                if (!XlIsNameStart(Xml[i])) { return 0xC00CEE61ul; }
                {
                    char an[64];
                    unsigned long ac = 0;
                    int a;
                    while (i < Len && XlIsNameChar(Xml[i]) && ac < 63) { an[ac++] = Xml[i++]; }
                    an[ac] = 0;
                    for (a = 0; a < nattrs; a++) {
                        if (XlStrEq(attrs[a], an)) { return 0xC00CEE3Cul; }
                    }
                    if (nattrs < 16) { XlStrCopy(attrs[nattrs], 64, an); nattrs++; }
                }
                while (i < Len && XlSpace(Xml[i])) { i++; }
                if (i >= Len) { return 0xC00CEE01ul; }
                if (Xml[i] != '=') { return 0xC00CEE25ul; }   /* no value at all */
                i++;
                while (i < Len && XlSpace(Xml[i])) { i++; }
                if (i >= Len) { return 0xC00CEE01ul; }
                if (Xml[i] != '"' && Xml[i] != '\'') { return 0xC00CEE24ul; }  /* unquoted */
                {
                    char q = Xml[i++];
                    int closed = 0;
                    while (i < Len) {
                        if (Xml[i] == q) { closed = 1; i++; break; }
                        i++;
                    }
                    if (!closed) { return 0xC00CEE01ul; }
                }
            }
            if (!empty) {
                if (depth < 32) {
                    XlStrCopy(stack[depth], 64, name);
                    depth++;
                }
            }
        }
    }
    if (depth != 0) { return 0xC00CEE01ul; }
    if (!sawElement) { return 0xC00CEE3Aul; }
    return 0;
}