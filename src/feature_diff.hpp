#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Readable lines (Spanish) for every PokoHex-feature change between the
// loaded CMNDAT payload and the edited one: villagers, abilities, function
// flags, catalogue and photo history. Inventory, coins and name are not
// covered (ui::compute_diff does those). Empty when nothing changed or the
// version has no features. item_names: one name per item id (romfs items).
std::vector<std::string> feature_diff_lines(const std::vector<uint8_t>& before,
                                            const std::vector<uint8_t>& after, uint32_t version,
                                            const std::vector<std::string>& item_names);
