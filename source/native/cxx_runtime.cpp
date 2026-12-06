#include <stddef.h>
#include <stdlib.h>

typedef void (*initializer_t)(void);

#pragma section(".CRT$XCA", read)
#pragma section(".CRT$XCZ", read)
__declspec(allocate(".CRT$XCA")) initializer_t InitializersFirst[] = { nullptr };
__declspec(allocate(".CRT$XCZ")) initializer_t InitializersLast[] = { nullptr };

extern "C" void RunCxxInitializers(void)
{
    for (initializer_t *entry = InitializersFirst + 1; entry < InitializersLast; ++entry) {
        if (*entry) {
            (*entry)();
        }
    }
}

void *operator new(size_t size)
{
    void *memory = malloc(size != 0 ? size : 1);
    if (!memory) {
        abort();
    }
    return memory;
}

void *operator new[](size_t size) { return ::operator new(size); }
void operator delete(void *memory) noexcept { free(memory); }
void operator delete[](void *memory) noexcept { free(memory); }
void operator delete(void *memory, size_t) noexcept { free(memory); }
void operator delete[](void *memory, size_t) noexcept { free(memory); }

extern "C" int _purecall(void)
{
    abort();
    return -1;
}
