module;

#include <errno.h>
#include <signal.h>
#include <stdio.h>

export module libc;

export using ::__acrt_iob_func;
export using ::_crt_signal_t;
export using ::_errno;
export using ::fileno;
