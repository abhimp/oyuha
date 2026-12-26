#include <std.h>

int main(void)
{
    unsigned long now;

    if (print_str("Hello, world! (no libc)\n") < 0) {
        return 1;
    }

    if (get_unix_time(&now) == 0) {
        print_str("vDSO clock_gettime: ");
        print_ulong(now);
        print_str("s\n");
    } else {
        print_str("vDSO clock_gettime unavailable\n");
    }

    return 0;
}
