//
//  device.h
//  home-controller
//
//  Created by Piotr Brzeski on 2024-12-01.
//  Copyright © 2024-2026 Brzeski.net. All rights reserved.
//

#pragma once

#include "system_base.h"
#include <vector>
#include <functional>
#include <atomic>
#include <thread>
#include <cassert>

namespace home {

template<typename State>
class device {
public:
	using callback = std::function<void()>;
	
	device(std::string const& name, system_base& system, std::vector<callback> update_callbacks = {})
		: m_name(name)
		, m_system(system)
		, m_update_callbacks(std::move(update_callbacks))
	{
	}
	
	void set(State state) {
		thread_checker();
		m_system.set(m_name, state);
	}
	
	// Thread-safe methods
	State state() const {
		return m_state;
	}
	void update(State state) {
		thread_checker();
		if(state != m_state) {
			m_state = state;
			for(auto& callback : m_update_callbacks) {
				callback();
			}
		}
	}
	
private:
	void thread_checker() {
#ifndef NDEBUG
		static auto first_thread = std::this_thread::get_id();
		auto thread = std::this_thread::get_id();
		assert(thread == first_thread);
#endif
	}
	
	std::string           m_name;
	system_base&          m_system;
	std::atomic<State>    m_state = {};
	std::vector<callback> m_update_callbacks;
};

using outlet = device<bool>;

class bulb: public device<std::uint8_t> {
public:
	static constexpr std::uint8_t zero_brightness = 0;
	static constexpr std::uint8_t min_brightness = 1;

	bulb(std::string const& name, system_base& system, std::uint8_t max_level, std::vector<callback> update_callbacks = {})
		: device(name, system, std::move(update_callbacks))
		, m_max_level(max_level)
	{
		assert(m_max_level >= min_brightness);
	}

	// Thread-safe: the value is immutable after construction
	std::uint8_t max_level() const {
		return m_max_level;
	}

private:
	std::uint8_t const m_max_level;
};

}
