#define UNICODE
#define _UNICODE

#include <windows.h>
#include <shellapi.h>

int wmain(int argc, wchar_t **argv);

int main(void) {
    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    int rc = 1;

    if (!argv) {
        return rc;
    }

    rc = wmain(argc, argv);
    LocalFree(argv);
    return rc;
}
