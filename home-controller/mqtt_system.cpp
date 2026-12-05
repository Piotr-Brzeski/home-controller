//
//  mqtt_system.cpp
//  home-controller
//
//  Created by Piotr Brzeski on 2023-12-17.
//  Copyright © 2023-2026 Brzeski.net. All rights reserved.
//

#include "mqtt_system.h"
#include "json.h"
#include "exception.h"
#include <array>
#include <vector>
#include <optional>
#include <string_view>
#include <span>
#include <algorithm>
#include <chrono>
#include <cassert>
#include <iostream>

namespace home {

struct bulb_profile {
	std::uint8_t max_level;
	// Command setting the given level (0..max_level)
	std::string const& (*command)(std::uint8_t level);
	// Level read from the device state, nothing if the state does not contain it
	std::optional<std::uint8_t> (*level_from_state)(json_value const& state);
	// Message making the device report its current state
	std::string const& (*ping_command)();
	// Ping is published on "<device>/get" if set, on "<device>/set" otherwise
	bool ping_with_get;
	// Required configuration of the physical device and of the channel, verified at start
	// (never changed). Requirements of all used channels of the device are merged.
	std::span<configuration_value const> configuration;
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

std::string const& ping_command() {
	// Setting the (constant) color temperature makes the bulb report its state
	static auto const command = std::string("{\"color_temp\":250}");
	return command;
}

bulb_profile const tradfri_profile = {
	.max_level = static_cast<std::uint8_t>(raw_brightness_levels.size() - 1),
	.command = command,
	.level_from_state = level_from_state,
	.ping_command = ping_command,
	.ping_with_get = false,
	.configuration = {},
};

// Aqara Dual Relay T2 - each channel is a separate bulb with levels 0-1

constexpr auto relay_endpoints = std::array<std::string_view, 2>{"l1", "l2"};

template<std::size_t channel>
std::string const& relay_command(std::uint8_t level) {
	static auto const state_key = "\"state_" + std::string(relay_endpoints[channel]) + "\":";
	static auto const commands = std::array<std::string, 2>{
		"{" + state_key + "\"OFF\"}",
		"{" + state_key + "\"ON\"}",
	};
	if(level >= commands.size()) {
		throw exception("Invalid brightness value");
	}
	return commands[level];
}

template<std::size_t channel>
std::optional<std::uint8_t> relay_level_from_state(json_value const& state) {
	//	{"state_l1":"ON","state_l2":"OFF",...}
	static auto const state_key = "state_" + std::string(relay_endpoints[channel]);
	static auto const state_on = std::string("ON");
	auto state_value = state.get(state_key);
	if(state_value) {
		return state_value->get_string() == state_on ? 1 : 0;
	}
	return std::nullopt;
}

template<std::size_t channel>
std::string const& relay_ping_command() {
	// Read request for the channel state - must be sent on /get, /set would change the state
	static auto const command = "{\"state_" + std::string(relay_endpoints[channel]) + "\":\"\"}";
	return command;
}

constexpr auto relay_operation_mode_keys = std::array<char const*, relay_endpoints.size()>{
	"operation_mode_l1",
	"operation_mode_l2",
};

// Device: channels must be independent (interlock switches the other channel off)
// and relays must control the load (not "pulse" or "dry" mode).
// Channel: input (S1/S2) must control the relay ("decoupled" only sends an action,
// which is not handled, so the wall switch would stop working).
template<std::size_t channel>
constexpr auto relay_configuration = std::array{
	configuration_value{"interlock", "OFF"},
	configuration_value{"mode", "power"},
	configuration_value{relay_operation_mode_keys[channel], "control_relay"},
};

template<std::size_t channel>
constexpr bulb_profile relay_profile = {
	.max_level = 1,
	.command = relay_command<channel>,
	.level_from_state = relay_level_from_state<channel>,
	.ping_command = relay_ping_command<channel>,
	.ping_with_get = true,
	.configuration = relay_configuration<channel>,
};

// Supported models

struct channel_profile {
	std::string_view    endpoint; // empty for single channel devices
	bulb_profile const* profile;
};

constexpr auto tradfri_channels = std::array{
	channel_profile{"", &tradfri_profile}
};

constexpr auto relay_channels = std::array{
	channel_profile{relay_endpoints[0], &relay_profile<0>},
	channel_profile{relay_endpoints[1], &relay_profile<1>}
};

struct model_profile {
	std::string_view                  model_id;
	std::span<channel_profile const>  channels;
};

constexpr auto model_profiles = std::array{
	model_profile{"TRADFRI bulb GU10 WS 400lm", tradfri_channels},
	model_profile{"TRADFRI bulb GU10 WS 345lm", tradfri_channels},
	model_profile{"TRADFRIbulbGU10WS345lm",     tradfri_channels},
	model_profile{"lumi.switch.acn047",         relay_channels}
};

// Message making the device report the given configuration (published on "<device>/get")
std::string configuration_request(std::span<configuration_value const> configuration) {
	auto request = std::string("{");
	for(auto const& value : configuration) {
		if(request.size() > 1) {
			request += ',';
		}
		request += '"';
		request += value.key;
		request += "\":\"\"";
	}
	request += '}';
	return request;
}

// Result of the configuration check:
//   nothing - the state does not contain the whole configuration (yet),
//   empty string - configuration is correct,
//   error message otherwise.
std::optional<std::string> configuration_error(std::string const& device,
                                               std::span<configuration_value const> configuration,
                                               json_value const& state) {
	auto values = std::vector<json_value>();
	values.reserve(configuration.size());
	for(auto const& required : configuration) {
		auto value = state.get(required.key);
		if(!value) {
			return std::nullopt;
		}
		values.push_back(*value);
	}
	auto errors = std::string();
	for(std::size_t i = 0; i < configuration.size(); ++i) {
		auto actual = std::string();
		try {
			actual = values[i].get_string();
		}
		catch(std::exception const&) {
			actual = "<not a string>";
		}
		if(actual != configuration[i].value) {
			if(!errors.empty()) {
				errors += ", ";
			}
			errors += std::string(configuration[i].key) + " is \"" + actual + "\" (required \"" + configuration[i].value + "\")";
		}
	}
	if(errors.empty()) {
		return errors;
	}
	return "Invalid configuration of \"" + device + "\": " + errors;
}

std::span<channel_profile const> find_channels(std::string const& model_id) {
	for(auto const& entry : model_profiles) {
		if(entry.model_id == model_id) {
			return entry.channels;
		}
	}
	return {};
}

}

mqtt_system::mqtt_system(mqtt_config configuration)
	: mqtt_queue(std::move(configuration))
{
	enumerate_devices();
}

mqtt_system::bulb_entry const& mqtt_system::entry(std::string const& name) const {
	auto it = m_bulbs.find(name);
	if(it == m_bulbs.end()) {
		throw exception("Unknown bulb: " + name);
	}
	return it->second;
}

bulb_profile const& mqtt_system::profile(std::string const& name) const {
	return *entry(name).profile;
}

std::string mqtt_system::channel_name(std::string const& device_name, std::string_view endpoint) {
	auto name = device_name;
	name += '/';
	name += endpoint;
	return name;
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
		if(!model_value) {
			continue;
		}
		auto const& model = model_value->get_string();
		auto channels = find_channels(model);
		if(channels.empty()) {
			std::cout << "\n*** " + model << std::endl;
			continue;
		}
		auto device_name = device_description[name_key].get_string();
		for(auto const& channel : channels) {
			auto name = channel.endpoint.empty() ? device_name : channel_name(device_name, channel.endpoint);
			m_bulbs.emplace(std::move(name), bulb_entry{channel.profile, device_name, std::string(channel.endpoint)});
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
	// Channels of multi-channel devices report their state on the physical device channel,
	// which has to be subscribed only once, even if several of its channels are used.
	auto channel_names = std::vector<std::string>();
	channel_names.reserve(names.size());
	for(auto const& name : names) {
		auto const& bulb = entry(name);
		if(!bulb.profile->configuration.empty()) {
			// Checked once per physical device, with requirements of all its used channels
			auto& required = m_configuration_checks[bulb.device].configuration;
			for(auto const& value : bulb.profile->configuration) {
				auto same_key = [&value](configuration_value const& other) {
					return std::string_view(other.key) == value.key;
				};
				if(std::ranges::none_of(required, same_key)) {
					required.push_back(value);
				}
			}
		}
		if(bulb.endpoint.empty()) {
			channel_names.push_back(name);
			continue;
		}
		auto [channels_it, added] = m_channels.try_emplace(bulb.device);
		if(added) {
			channel_names.push_back(bulb.device);
		}
		channels_it->second.push_back(name);
	}
	subscribe(channel_names, std::bind(&mqtt_system::call, this, std::placeholders::_1, std::placeholders::_2));
	verify_configuration();
}

void mqtt_system::verify_configuration() {
	if(m_configuration_checks.empty()) {
		return;
	}
	constexpr auto timeout = std::chrono::seconds(10);
	constexpr auto retry_interval = std::chrono::seconds(2);
	auto const deadline = std::chrono::steady_clock::now() + timeout;
	auto all_done = [this]() {
		return std::ranges::all_of(m_configuration_checks, [](auto const& check) { return check.second.done; });
	};
	auto lock = std::unique_lock(m_configuration_mutex);
	while(!all_done()) {
		auto const now = std::chrono::steady_clock::now();
		if(now >= deadline) {
			break;
		}
		// Request (again) the configuration from devices which have not reported it yet
		// (the reply may be lost if it arrives before the subscription is active)
		auto requests = std::vector<std::pair<std::string, std::string>>();
		for(auto const& [device, check] : m_configuration_checks) {
			if(!check.done) {
				requests.emplace_back(device, configuration_request(check.configuration));
			}
		}
		lock.unlock();
		for(auto const& [device, request] : requests) {
			publish_get(device, request);
		}
		lock.lock();
		m_configuration_condition.wait_until(lock, std::min(now + retry_interval, deadline), all_done);
	}
	auto errors = std::string();
	for(auto const& [device, check] : m_configuration_checks) {
		auto error = check.done ? check.error : "Configuration of \"" + device + "\" not received";
		if(!error.empty()) {
			if(!errors.empty()) {
				errors += "; ";
			}
			errors += error;
		}
	}
	if(!errors.empty()) {
		throw exception(errors);
	}
}

void mqtt_system::stop() {
	mqtt_reader_queue::stop();
}

void mqtt_system::ping(std::string const& name) {
	auto const& bulb = entry(name);
	auto const& device_profile = *bulb.profile;
	if(device_profile.ping_with_get) {
		publish_get(bulb.device, device_profile.ping_command());
	}
	else {
		publish(bulb.device, device_profile.ping_command());
	}
}

void mqtt_system::set(std::string const& name, std::uint8_t brightness) {
	auto const& bulb = entry(name);
	auto const& device_profile = *bulb.profile;
	if(brightness > device_profile.max_level) {
		throw exception("Invalid brightness value");
	}
	// Channels of multi-channel devices are controlled through the physical device
	// (the command selects the channel, e.g. {"state_l1":"ON"})
	publish(bulb.device, device_profile.command(brightness));
}

void mqtt_system::call(std::string const& name, std::string message) {
	try {
		auto state_json = json(std::move(message));
		auto state = state_json.get();
		auto check_it = m_configuration_checks.find(name);
		if(check_it != m_configuration_checks.end()) {
			auto lock = std::lock_guard(m_configuration_mutex);
			auto& check = check_it->second;
			if(!check.done) {
				auto error = configuration_error(name, check.configuration, state);
				if(error) {
					check.done = true;
					check.error = std::move(*error);
					m_configuration_condition.notify_all();
				}
			}
		}
		auto channels_it = m_channels.find(name);
		if(channels_it != m_channels.end()) {
			// State of a multi-channel device - report it for each used channel only.
			// A channel missing in the state (e.g. empty zigbee2mqtt cache after start) is not an error.
			for(auto const& channel : channels_it->second) {
				auto level = profile(channel).level_from_state(state);
				if(level) {
					m_callback(channel, *level);
				}
			}
			return;
		}
		auto level = profile(name).level_from_state(state);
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
