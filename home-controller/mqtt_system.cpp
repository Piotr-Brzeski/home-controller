//
//  mqtt_system.cpp
//  home-controller
//
//  Created by Piotr Brzeski on 2023-12-17.
//  Copyright © 2023-2024 Brzeski.net. All rights reserved.
//

#include "mqtt_system.h"
#include "json.h"
#include "exception.h"
#include <array>
#include <vector>
#include <optional>
#include <string_view>
#include <cassert>

#include <iostream>

namespace home {

struct bulb_profile {
	std::uint8_t max_level;
	// Command setting the given level (0..max_level)
	std::string const& (*command)(std::uint8_t level);
	// Level read from the device state, nothing if the state does not contain it
	std::optional<std::uint8_t> (*level_from_state)(json_value const& state);
};

}

using namespace home;

namespace {

// IKEA TRADFRI bulbs

constexpr auto raw_brightness_levels = std::array<int, 8>{0, 2, 40, 83, 125, 165, 208, 249};

std::uint8_t brightness_from_raw(int raw_value) {
	if(raw_value < raw_brightness_levels[1]) return 0;
	if(raw_value < raw_brightness_levels[2]) return 1;
	if(raw_value < raw_brightness_levels[3]) return 2;
	if(raw_value < raw_brightness_levels[4]) return 3;
	if(raw_value < raw_brightness_levels[5]) return 4;
	if(raw_value < raw_brightness_levels[6]) return 5;
	if(raw_value < raw_brightness_levels[7]) return 6;
	return 7;
}

std::string const& command(std::uint8_t brightness) {
	static auto commands = std::vector<std::string>(8);
	if(brightness >= commands.size()) {
		throw exception("Invalid brightness value");
	}
	auto& command = commands[brightness];
	if(command.empty()) {
		command = "{\"brightness\":" + std::to_string(raw_brightness_levels[brightness]) + ",\"color_temp\":250}";
	}
	return command;
}

std::optional<std::uint8_t> level_from_state(json_value const& state) {
	//	{"brightness":100,"color_mode":"color_temp","color_temp":250,"color_temp_startup":454,"linkquality":248,"power_on_behavior":"previous","state":"ON","update":{"installed_version":587814449,"latest_version":587814449,"state":"idle"}}
	static auto const brightness_key = std::string("brightness");
	static auto const state_key = std::string("state");
	static auto const state_off = std::string("OFF");
	// When the bulb is off, "brightness" holds the last level used to restore it on power on,
	// so it must not be treated as the current brightness.
	auto state_value = state.get(state_key);
	if(state_value && state_value->get_string() == state_off) {
		return 0;
	}
	auto raw_brightness_value = state.get(brightness_key);
	if(raw_brightness_value) {
		return brightness_from_raw(raw_brightness_value->get_int());
	}
	return std::nullopt;
}

bulb_profile const tradfri_profile = {
	.max_level = static_cast<std::uint8_t>(raw_brightness_levels.size() - 1),
	.command = command,
	.level_from_state = level_from_state,
};

// Supported models

struct model_profile {
	std::string_view    model_id;
	bulb_profile const* profile;
};

constexpr auto model_profiles = std::array{
	model_profile{"TRADFRI bulb GU10 WS 400lm", &tradfri_profile},
	model_profile{"TRADFRI bulb GU10 WS 345lm", &tradfri_profile},
	model_profile{"TRADFRIbulbGU10WS345lm",     &tradfri_profile},
};

bulb_profile const* find_profile(std::string const& model_id) {
	for(auto const& entry : model_profiles) {
		if(entry.model_id == model_id) {
			return entry.profile;
		}
	}
	return nullptr;
}

}

mqtt_system::mqtt_system(mqtt_config configuration)
	: mqtt_queue(std::move(configuration))
{
	enumerate_devices();
}

bulb_profile const& mqtt_system::profile(std::string const& name) const {
	auto it = m_bulbs.find(name);
	if(it == m_bulbs.end()) {
		throw exception("Unknown bulb: " + name);
	}
	return *it->second;
}

void mqtt_system::enumerate_devices() {
	static auto const model_id_key = std::string("model_id");
	static auto const name_key = std::string("friendly_name");
	auto devices = mqtt::get_message(m_configuration.address, m_configuration.queue_name + "/bridge/devices");
	auto devices_json = json(std::move(devices));
	auto devices_list = devices_json.get();
	for(std::size_t i = 0; i < devices_list.size(); ++ i) {
		auto device_description = devices_list[i];
		auto model_value = device_description.get(model_id_key);
		if(model_value) {
			auto model = model_value->get_string();
			auto device_profile = find_profile(model);
			if(device_profile) {
				auto name = device_description[name_key].get_string();
				m_bulbs.emplace(std::move(name), device_profile);
			}
			else {
				// lumi.switch.acn047 = Aqara
				std::cout << "\n*** " + model << std::endl;
			}
		}
	}
}

device_type mqtt_system::get_device_type(std::string const& name) const {
	auto it = m_bulbs.find(name);
	if(it != m_bulbs.end()) {
		return device_type::bulb;
	}
	return device_type::none;
}

std::uint8_t mqtt_system::max_level(std::string const& name) const {
	return profile(name).max_level;
}

void mqtt_system::start(std::vector<std::string> const& names) {
	if(!m_callback) {
		return;
	}
	subscribe(names, std::bind(&mqtt_system::call, this, std::placeholders::_1, std::placeholders::_2));
}

void mqtt_system::stop() {
	mqtt_reader_queue::stop();
}

void mqtt_system::ping(std::string const& name) {
	static auto const ping_command = std::string("{\"color_temp\":250}");
	publish(name, ping_command);
}

void mqtt_system::set(std::string const& name, std::uint8_t brightness) {
	auto& device_profile = profile(name);
	if(brightness > device_profile.max_level) {
		throw exception("Invalid brightness value");
	}
	publish(name, device_profile.command(brightness));
}

void mqtt_system::call(std::string const& name, std::string message) {
	try {
		auto& device_profile = profile(name);
		auto state_json = json(std::move(message));
		auto level = device_profile.level_from_state(state_json.get());
		if(level) {
			m_callback(name, *level);
		}
		else {
			// TODO: Handle (log) error
		}
	}
	catch(...) {
		// TODO: Log error
		assert(false);
	}
}
