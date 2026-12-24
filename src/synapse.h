// Reads mouse profiles out of Razer Synapse 4's local database. Strictly read-only.
#pragma once
#include <string>
#include <vector>
#include "model.h"

namespace rz {

struct SynapseProfiles {
    std::vector<Profile> profiles;
    int active = 0;
    std::vector<std::wstring> notes;    // things that could not be carried over
};

std::wstring synapseDatabase();         // folder, empty when Synapse is not installed
// `base` supplies settings Synapse does not keep in the profile (sleep timer and so on).
bool importSynapse(const std::wstring& folder, const Model& m, const Profile& base, SynapseProfiles& out);

// Exposed for tests.
bool convertSynapse(const std::string& json, const Model& m, const Profile& base, SynapseProfiles& out);
bool leveldbFind(const std::vector<std::pair<bool, std::string>>& files, const std::string& key, std::string& value);  // first: true = .ldb table

} // namespace rz
