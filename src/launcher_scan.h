#pragma once

#include "storage.h"

namespace at {

std::vector<Game> scanEpicManifests(const fs::path& folder, bool& partial);
std::optional<Game> gogInstalledGame(std::wstring name, const fs::path& folder,
                                     const fs::path& exe, std::wstring arguments);
std::vector<Game> scanGogGames(bool& partial);

} // namespace at
