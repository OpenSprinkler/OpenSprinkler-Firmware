#include "hardware_detection.h"

namespace osboard {
namespace {

void detect_driver(HardwareDetection& result, I2cProbe probe_i2c) {
	if (probe_i2c(AC_DRIVER_ADDRESS)) {
		result.power_type = POWER_AC;
		result.driver_address = AC_DRIVER_ADDRESS;
	} else if (probe_i2c(DC_DRIVER_ADDRESS)) {
		result.power_type = POWER_DC;
		result.driver_address = DC_DRIVER_ADDRESS;
	} else if (probe_i2c(LATCH_DRIVER_ADDRESS)) {
		result.power_type = POWER_LATCH;
		result.driver_address = LATCH_DRIVER_ADDRESS;
	}
}

} // namespace

HardwareDetection detect_hardware(I2cProbe probe_i2c, Revision1Probe probe_revision1) {
	HardwareDetection result = {
		0,
		POWER_UNKNOWN,
		PROFILE_UNKNOWN,
		DRIVER_PCA9555,
		AC_DRIVER_ADDRESS,
		false,
		false,
	};

	if (probe_i2c(MAIN_IO_EXPANDER_ADDRESS)) {
		result.profile = PROFILE_OS_30;
		result.driver_kind = DRIVER_PCF8574;
		result.separate_main_io = true;
		detect_driver(result, probe_i2c);
		return result;
	}

	if (probe_revision1()) {
		result.revision = 1;
		result.profile = PROFILE_OS_31;
		detect_driver(result, probe_i2c);
		return result;
	}

	const bool has_revision4_eeprom = probe_i2c(EEPROM_ADDRESS + 2);
	const bool has_ch224_primary = probe_i2c(CH224_ADDRESS);
	const bool has_ch224_secondary = probe_i2c(CH224_ADDRESS + 1);
	if (has_revision4_eeprom || (has_ch224_primary && has_ch224_secondary)) {
		result.revision = 4;
		result.profile = PROFILE_OS_34;
		result.power_type = (has_ch224_primary && has_ch224_secondary) ? POWER_DC : POWER_AC;
		result.initialize_usb_pd = result.power_type == POWER_DC;
		return result;
	}

	result.revision = probe_i2c(EEPROM_ADDRESS) ? 3 : 2;
	result.profile = PROFILE_OS_32_33;
	detect_driver(result, probe_i2c);
	return result;
}

HardwareDetection detect_os4_hardware(I2cProbe probe_i2c) {
	const bool has_ch224_primary = probe_i2c(CH224_ADDRESS);
	const bool has_ch224_secondary = probe_i2c(CH224_ADDRESS + 1);
	const bool is_dc = has_ch224_primary && has_ch224_secondary;
	// ViriDrop v2.2 + C6 adapter: no PCA9555 at OS4's 0x20, main zone driver at 0x21.
	if (!is_dc && !probe_i2c(MAIN_IO_EXPANDER_ADDRESS) &&
		probe_i2c(VIRIDROP_MAIN_IO_EXPANDER_ADDRESS)) {
		return {
			0,
			POWER_AC,
			PROFILE_VIRIDROP_V22,
			DRIVER_PCA9555,
			VIRIDROP_MAIN_IO_EXPANDER_ADDRESS,
			false,
			false,
		};
	}
	return {
		0,
		is_dc ? POWER_DC : POWER_AC,
		PROFILE_OS_40,
		DRIVER_PCA9555,
		MAIN_IO_EXPANDER_ADDRESS,
		false,
		is_dc,
	};
}

} // namespace osboard
