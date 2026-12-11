#ifndef VV_MEP_CTYPE_H
#define VV_MEP_CTYPE_H
static inline int toupper(int c)
{
    return c >= 'a' && c <= 'z' ? c - ('a' - 'A') : c;
}
#endif
