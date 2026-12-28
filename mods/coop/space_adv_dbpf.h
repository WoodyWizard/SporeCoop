// Space adventure resources. The Space message handlers own request and transfer state.
#pragma once

#include <cstdint>
#include <vector>

#include "sporekit.h"

namespace spaceadv {

void init(const SkHost* host, SkMod* mod, bool (*menu_check)());
uint32_t adventure_asset_group();
bool can_mount(uint32_t scenario_id);

// Packing and mounting touch the resource manager. Call outside Present.
bool pack_adventure_dbpf(uint32_t scenario_id, uint32_t group_id, std::vector<uint8_t>& out_pkg);
bool mount_adventure_dbpf(uint32_t scenario_id, const std::vector<uint8_t>& pkg_bytes);

// World/session reset schedules unregistration. Closing waits for the menu and an idle baker.
void unmount_all_adventure_dbs();
void adv_dbpf_close_tick(double now);

} // namespace spaceadv
