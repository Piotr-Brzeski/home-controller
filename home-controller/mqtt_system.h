//
//  mqtt_system.h
//  home-controller
//
//  Created by Piotr Brzeski on 2023-12-17.
//  Copyright © 2023-2026 Brzeski.net. All rights reserved.
//

#pragma once

#include "system_base.h"
#include "mqtt_queue.h"
#include <map>
#include <mutex>
#include <condition_variable>
#include <string>
#include <string_view>
#include <vector>

namespace home {

// Model specific behaviour of a bulb (defined in mqtt_system.cpp)
struct bulb_profile;

// Setting of the device which has to have the given value (as reported in the device state)
struct configuration_value {
	char const* key;
	char const* value;
};

// Devices with several independent channels (e.g. Aqara Dual Relay T2) are exposed
// as separate logical bulbs, one per channel, named "<friendly_name>/<endpoint>"
// (zigbee2mqtt endpoint naming convention), e.g. "Kitchen Relay/l1", "Kitchen Relay/l2".
// Each used channel has to be listed in a group in the configuration file, e.g.:
//   { "name": "KitchenLight", "devices": ["Kitchen Relay/l1"] }
// Configuration of used devices which require specific settings (e.g. interlock of the relay)
// is verified in start(). It is never changed - start() throws if it is not correct.
class mqtt_system: public system_base, public mqtt_queue {
public:
	mqtt_system(mqtt_config configuration);

	device_type get_device_type(std::string const& name) const override;
	std::uint8_t max_level(std::string const& name) const override;
	void start(std::vector<std::string> const& names) override;
	void stop() override;
	void ping(std::string const& name) override;
	void set(std::string const& name, std::uint8_t brightness) override;

private:
	struct bulb_entry {
		bulb_profile const* profile;
		std::string         device;   // physical device name (zigbee2mqtt friendly_name)
		std::string         endpoint; // channel of a multi-channel device, empty otherwise
	};
	struct configuration_check {
		// required configuration of the device and of all its used channels
		std::vector<configuration_value> configuration;
		bool                             done = false; // configuration received
		std::string                      error;        // empty if the configuration is correct
	};

	void enumerate_devices();
	void call(std::string const& channel, std::string message);
	// Waits for configuration of devices in m_configuration_checks, throws if it is not correct
	void verify_configuration();
	bulb_entry const& entry(std::string const& name) const;
	bulb_profile const& profile(std::string const& name) const;
	// Name of the logical bulb representing the given channel of a multi-channel device
	static std::string channel_name(std::string const& device_name, std::string_view endpoint);

	// logical bulb name => entry (filled in the constructor, read-only afterwards)
	std::map<std::string, bulb_entry> m_bulbs;
	// physical multi-channel device name => names of its used channels
	// (filled in start() before subscribing, read-only afterwards)
	std::map<std::string, std::vector<std::string>> m_channels;
	// physical device name => configuration check (keys set in start() before subscribing,
	// values guarded by m_configuration_mutex)
	std::map<std::string, configuration_check> m_configuration_checks;
	std::mutex                                 m_configuration_mutex;
	std::condition_variable                    m_configuration_condition;
};

}
