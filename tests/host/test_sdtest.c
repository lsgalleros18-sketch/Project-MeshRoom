#include "mesh_sdtest_core.h"
#include <assert.h>
#include <stdint.h>
#include <string.h>

int main(void)
{
    uint8_t a[MESH_SDTEST_CHUNK], b[MESH_SDTEST_CHUNK];
    mesh_sdtest_pattern(a, sizeof(a), 0, 1234);
    mesh_sdtest_pattern(b, sizeof(b), 0, 1234);
    assert(memcmp(a, b, sizeof(a)) == 0);
    assert(a[0] == 0 && a[256] == 0xff && a[512] == 0xaa && a[768] == 0x55);
    size_t first; uint32_t count;
    assert(mesh_sdtest_compare(a, sizeof(a), 0, 1234, &first, &count));
    a[3000] ^= 1; a[3500] ^= 0x80;
    assert(!mesh_sdtest_compare(a, sizeof(a), 0, 1234, &first, &count));
    assert(first == 3000 && count == 2);
    assert(mesh_sdtest_kbps(1024 * 10, 1000) == 10);
    assert(mesh_sdtest_kbps(5, 0) == 0);
    assert(strstr(mesh_sdtest_hint(MESH_SDTEST_HINT_NO_FILESYSTEM), "never formats"));
    return 0;
}
