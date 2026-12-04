//
//  mqtt_system.h
//  home-controller
//
//  Created by Piotr Brzeski on 2023-12-17.
//  Copyright © 2023-2024 Brzeski.net. All rights reserved.
//

#pragma once

#include "system_base.h"
#include "mqtt_queue.h"
#include <map>

namespace home {

// Model specific behaviour of a bulb (defined in mqtt_system.cpp)
struct bulb_profile;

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
	void enumerate_devices();
	void call(std::string const& channel, std::string message);
	bulb_profile const& profile(std::string const& name) const;

	// name => profile (filled in the constructor, read-only afterwards)
	std::map<std::string, bulb_profile const*> m_bulbs;
};

}
