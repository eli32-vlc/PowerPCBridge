#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "viewer/viewer.h"

bool seamless_viewer_enabled();
int run_seamless_viewer(const uint8_t* map, size_t size, const DisplayFileHeader* head,
                        const std::string& session, const std::string& self,
                        const std::string& sysroot);
