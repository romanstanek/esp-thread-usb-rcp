#include <assert.h>
#include <stdio.h>
#include "zbt2.h"

int main(void)
{
    uint8_t name[] = {16, 3, 'A', 0, ' ', 0, 'Z', 0, 'b', 0, 'T', 0, '-', 0, '2', 0};
    assert(zbt2_candidate(0x303a, 0x4001, name, sizeof name));
    assert(zbt2_candidate(0x303a, 0x831a, name, sizeof name));
    assert(!zbt2_candidate(0x303a, 0x1001, name, sizeof name));
    assert(!zbt2_candidate(0x1234, 0x4001, name, sizeof name));
    assert(!zbt2_candidate(0x303a, 0x4001, NULL, 0));
    for (size_t n = 0; n < sizeof name; ++n)
        assert(!zbt2_candidate(0x303a, 0x4001, name, n));
    name[15] = 1;
    assert(!zbt2_candidate(0x303a, 0x4001, name, sizeof name));
    name[15] = 0;
    name[14] = '1';
    assert(!zbt2_candidate(0x303a, 0x4001, name, sizeof name));
    puts("PASS  ZBT-2 USB discovery identifiers and UTF-16 product matching");
}
