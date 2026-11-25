#ifndef IMPLOSION_BIONIC_ERRNO_H
#define IMPLOSION_BIONIC_ERRNO_H

#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

extern const char *_bionic_ctype_;
extern FILE _bionic_sF[3];

int *bionic_errno(void);
char *bionic_strerror(int errnum);

#ifdef __cplusplus
}
#endif

#endif // IMPLOSION_BIONIC_ERRNO_H
