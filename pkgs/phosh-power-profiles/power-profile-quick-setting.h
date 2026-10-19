/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include "quick-setting.h"

#define PHOSH_TYPE_POWER_PROFILE_QUICK_SETTING (phosh_power_profile_quick_setting_get_type ())
G_DECLARE_FINAL_TYPE (PhoshPowerProfileQuickSetting, phosh_power_profile_quick_setting,
                      PHOSH, POWER_PROFILE_QUICK_SETTING, PhoshQuickSetting)
