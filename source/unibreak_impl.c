/* libunibreak 8.0.1 (third_party/libunibreak, zlib license): Unicode line breaking (UAX #14)
   for wrap.c. Only the line-breaking part is vendored; its code is compiled here, once, so the
   builds (which compile every .c file in source/) need no changes. wrap.c includes linebreak.h. */
#include "../third_party/libunibreak/unibreakbase.c"
#include "../third_party/libunibreak/unibreakdef.c"
#include "../third_party/libunibreak/eastasianwidthdef.c"
#include "../third_party/libunibreak/linebreakdata.c"
#include "../third_party/libunibreak/linebreakdef.c"
#include "../third_party/libunibreak/linebreak.c"
