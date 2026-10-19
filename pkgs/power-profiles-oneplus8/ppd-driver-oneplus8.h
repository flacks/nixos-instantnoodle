/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include "ppd-driver-platform.h"

#define PPD_TYPE_DRIVER_ONEPLUS8 (ppd_driver_oneplus8_get_type ())
G_DECLARE_FINAL_TYPE (PpdDriverOneplus8, ppd_driver_oneplus8, PPD, DRIVER_ONEPLUS8, PpdDriverPlatform)
