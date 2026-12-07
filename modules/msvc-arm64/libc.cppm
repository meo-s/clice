module;

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <arm_neon.h>

export module libc;

export using ::__acrt_iob_func;
export using ::_crt_signal_t;
export using ::_errno;
export using ::fileno;
export using ::int8x16_t;
export using ::uint8x16_t;
