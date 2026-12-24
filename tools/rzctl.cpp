// Developer CLI: list interfaces, send raw commands, listen for events.
#include "../src/hid.h"
#include <cstdio>
#include <cstdlib>
using namespace rz;

int wmain(int argc, wchar_t** argv) {
    auto all = enumerateRazer();
    std::wstring cmd = argc > 1 ? argv[1] : L"list";
    if (cmd == L"list") {
        for (auto& p : all)
            wprintf(L"pid %04x mi %2d col %2d usage %04x:%04x feat %3d in %3d %s\n", p.pid, p.iface, p.collection,
                    p.usagePage, p.usage, p.featureLen, p.inputLen, p.container.c_str());
        return 0;
    }
    // get <pid> <iface> <size,cls,id[,args...]> ...   (hex). Only read commands (id >= 0x80) unless "set".
    if ((cmd == L"get" || cmd == L"set") && argc > 4) {
        int pid = wcstol(argv[2], 0, 16), mi = wcstol(argv[3], 0, 16);
        Channel ch;
        for (auto& p : all)
            if (p.pid == pid && p.iface == mi && p.featureLen == 91 && ch.open(p.path)) break;
        if (!ch.isOpen()) { puts("no control interface"); return 1; }
        for (int i = 4; i < argc; i++) {
            std::vector<uint8_t> b;
            for (wchar_t* s = argv[i]; *s;) { b.push_back((uint8_t)wcstol(s, &s, 16)); if (*s == L',') s++; }
            if (b.size() < 3) continue;
            if (cmd == L"get" && b[2] < 0x80) { puts("refusing write in get mode"); return 1; }
            std::vector<uint8_t> out;
            Status st = ch.transact(b[1], b[2], b[0], std::vector<uint8_t>(b.begin() + 3, b.end()), &out);
            printf("%-28ls %-11s", argv[i], statusName(st));
            if (st == Status::Ok) for (size_t k = 0; k < out.size() && k < 48; k++) printf(" %02x", out[k]);
            puts("");
        }
        return 0;
    }
    puts("usage: rzctl list | get <pid> <iface> <size,cls,id,args..>... | set ...");
    return 1;
}
