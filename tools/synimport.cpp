// Prints what RzLite would import from Razer Synapse. Writes nothing.
#include "../src/synapse.h"
#include <cstdio>
int wmain(int argc, wchar_t** argv) {
    std::wstring dir = argc > 1 ? argv[1] : rz::synapseDatabase();
    for (auto& m : rz::models()) {
        rz::SynapseProfiles o;
        bool ok = rz::importSynapse(dir, m, rz::factoryProfile(m), o);
        printf("%s: %s, %zu profile(s), active %d\n", m.key, ok ? "ok" : "nothing found", o.profiles.size(), o.active);
        rz::Config c; c.devices[m.key].profiles = o.profiles;
        if (ok && argc > 2) puts(rz::serialize(c).c_str());
        for (auto& n : o.notes) wprintf(L"  note: %s\n", n.c_str());
    }
}
