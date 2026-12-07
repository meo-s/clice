#pragma once
#pragma clang system_header
    #define assert(expression) ((void)0)
#define _UPPER   0x01     // uppercase letter
#define _LOWER   0x02     // lowercase letter
#define _DIGIT   0x04     // digit[0-9]
#define _SPACE   0x08     // tab, carriage return, newline, vertical tab, or form feed
#define _PUNCT   0x10     // punctuation character
#define _CONTROL 0x20     // control character
#define _BLANK   0x40     // space char (tab is handled separately)
#define _HEX     0x80     // hexadecimal digit
#define stdout (__acrt_iob_func(1))
#define stderr (__acrt_iob_func(2))
#define _CRT_ASSERT         2
    #define _RPTF0(rptno, msg)
#define EPERM           1
#define ESRCH           3
#define EINTR           4
#define EPIPE           32
    #define EINVAL          22
#define LC_ALL          0
#define LC_COLLATE      1
#define LC_CTYPE        2
#define LC_MONETARY     3
#define LC_NUMERIC      4
#define LC_TIME         5
#define LC_MAX          LC_TIME
    #define alloca _alloca
#define SIGINT          2   // interrupt
#define SIGTERM         15  // Software termination signal from kill
#define SIG_DFL ((_crt_signal_t)0)     // default signal action
#define SIG_IGN ((_crt_signal_t)1)     // ignore signal
#define SEEK_END    2
    #define errno (*_errno())
#define FLT_EVAL_METHOD __FLT_EVAL_METHOD__
#define FLT_RADIX __FLT_RADIX__
#define va_start(ap, param) __builtin_va_start(ap, param)
#define va_end(ap) __builtin_va_end(ap)
#define va_arg(ap, type) __builtin_va_arg(ap, type)
#define offsetof(t, d) __builtin_offsetof(t, d)
#define _mm256_extract_epi64(X, N)   ((long long)__builtin_ia32_vec_ext_v4di((__v4di)(__m256i)(X), (int)(N)))
#define SCHAR_MAX __SCHAR_MAX__
#define INT_MAX   __INT_MAX__
#define SCHAR_MIN (-__SCHAR_MAX__-1)
#define INT_MIN   (-__INT_MAX__  -1)
#define UINT_MAX  (__INT_MAX__  *2U +1U)
#define CHAR_BIT  __CHAR_BIT__
#define ULLONG_MAX (__LONG_LONG_MAX__*2ULL+1ULL)
