#include <cstdio>

// The printf library's character sink (third_party/printf): the specs' printf_ calls write to stdout.
extern "C" void putchar_(char c) {
	putchar(c);
}
