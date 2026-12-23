#include <cos/memory.h>

#include <assert.h>
#include <stdio.h>

int main(void)
{
    unsigned char bytes[] = {0, 1, 2, 3, 4, 5};
    const unsigned char source[] = {0x80, 0xff, 0x7f, 0};

    assert(memset(bytes + 1, 0x123, 2) == bytes + 1);
    assert(bytes[0] == 0 && bytes[1] == 0x23 && bytes[2] == 0x23 && bytes[3] == 3);
    assert(memset(bytes, 0, 0) == bytes && bytes[1] == 0x23);

    assert(memcpy(bytes, source, sizeof(source)) == bytes);
    assert(memcmp(bytes, source, sizeof(source)) == 0);
    assert(bytes[4] == 4);
    assert(memcpy(bytes, source, 0) == bytes && bytes[0] == 0x80);
    assert(memcmp(source, source + 2, 1) > 0);
    assert(memcmp(source + 2, source, 1) < 0);
    assert(memcmp(source, source + 2, 0) == 0);

    assert(memmove(bytes + 1, bytes, 4) == bytes + 1);
    assert(bytes[0] == 0x80 && bytes[1] == 0x80 && bytes[2] == 0xff);
    assert(bytes[3] == 0x7f && bytes[4] == 0 && bytes[5] == 5);

    assert(memmove(bytes, bytes + 1, 4) == bytes);
    assert(memcmp(bytes, source, sizeof(source)) == 0 && bytes[5] == 5);
    assert(memmove(bytes, bytes, sizeof(bytes)) == bytes);
    assert(memmove(bytes + 1, bytes, 0) == bytes + 1 && bytes[1] == 0xff);

    puts("memory tests passed");
    return 0;
}
