//
//  bulbs_group.cpp
//  home-controller
//
//  Created by Piotr Brzeski on 2023-06-13.
//  Copyright © 2023-2026 Brzeski.net. All rights reserved.
//

#include "bulbs_group.h"
#include <algorithm>
#include <numeric>
#include <cmath>
#include <cassert>

using namespace home;

namespace {

constexpr auto timeout = std::chrono::milliseconds(600);

}

bulbs_group::bulbs_group() {
	m_thread = std::thread([this](){
		auto lock = std::unique_lock(m_mutex);
		while(m_run) {
			if(m_send_time) {
				if((*m_send_time) < clock::now()) {
					send_status();
					m_send_time.reset();
				}
				else {
					m_condition.wait_until(lock, *m_send_time);
				}
			}
			else {
				m_condition.wait(lock);
			}
		}
	});
}

bulbs_group::~bulbs_group() {
	{
		auto lock = std::lock_guard(m_mutex);
		m_run = false;
	}
	m_condition.notify_one();
	m_thread.join();
}

void bulbs_group::add(bulb_get get, bulb_set set, std::uint8_t max_level) {
	assert(max_level >= bulb::min_brightness);
	auto lock = std::lock_guard(m_mutex);
	m_members.push_back({get, set});
	m_status.push_back(bulb::zero_brightness);
	m_max.push_back(max_level);
	m_to_set.push_back(false);
}

void bulbs_group::toggle() {
	auto lock = std::lock_guard(m_mutex);
	prepare_status(false);
	{
		bool is_on = std::ranges::any_of(m_status, [](auto& m){ return m != bulb::zero_brightness; });
		for(std::size_t i = 0; i < size(); ++i) {
			set(i, is_on ? bulb::zero_brightness : m_max[i]);
		}
	}
	send();
}

// Increases the bulb with the lowest relative brightness after the increase: (status + 1) / max.
// On a tie the first bulb is selected.
void bulbs_group::increase() {
	auto lock = std::lock_guard(m_mutex);
	prepare_status(false);
	{
		assert(size() > 0);
		std::optional<std::size_t> index;
		for(std::size_t i = 0; i < size(); ++i) {
			if(m_status[i] >= m_max[i]) {
				continue;
			}
			// (status[i] + 1) / max[i] < (status[index] + 1) / max[index]
			if(!index || (m_status[i] + 1U) * m_max[*index] < (m_status[*index] + 1U) * m_max[i]) {
				index = i;
			}
		}
		if(index) {
			set(*index, m_status[*index] + 1);
		}
	}
	send();
}

// Decreases the bulb with the highest relative brightness: status / max.
// On a tie the last bulb is selected.
void bulbs_group::decrease() {
	auto lock = std::lock_guard(m_mutex);
	prepare_status(false);
	{
		assert(size() > 0);
		std::optional<std::size_t> index;
		for(std::size_t i = size(); i > 0; --i) {
			auto j = i - 1;
			if(m_status[j] == bulb::zero_brightness) {
				continue;
			}
			// status[j] / max[j] > status[index] / max[index]
			if(!index || unsigned{m_status[j]} * m_max[*index] > unsigned{m_status[*index]} * m_max[j]) {
				index = j;
			}
		}
		if(index) {
			set(*index, m_status[*index] - 1);
		}
	}
	send();
}

// 0 - 100
// The total number of levels is distributed with the largest remainder method:
// every bulb gets floor(brightness% of its max) and the missing levels go to the bulbs
// with the largest fractional part (on a tie to the bulb with the lower index).
void bulbs_group::set_brigntness(std::uint8_t brightness) {
	if(brightness > 100) {
		assert(false);
		brightness = 100;
	}
	auto lock = std::lock_guard(m_mutex);
	prepare_status(false);
	{
		auto max = std::reduce(m_max.begin(), m_max.end(), 0U);
		auto total = static_cast<unsigned>(std::round(brightness/100.0 * max));
		// Ideal level of a bulb is brightness * max[i] / 100 = levels[i] + remainders[i] / 100
		auto levels = std::vector<std::uint8_t>(size());
		auto remainders = std::vector<unsigned>(size());
		auto assigned = 0U;
		for(std::size_t i = 0; i < size(); ++i) {
			auto ideal = unsigned{brightness} * m_max[i];
			levels[i] = static_cast<std::uint8_t>(ideal / 100);
			remainders[i] = ideal % 100;
			assigned += levels[i];
		}
		assert(assigned <= total);
		auto order = std::vector<std::size_t>(size());
		std::iota(order.begin(), order.end(), 0);
		std::ranges::stable_sort(order, [&remainders](auto a, auto b){ return remainders[a] > remainders[b]; });
		for(auto i : order) {
			if(assigned >= total) {
				break;
			}
			if(levels[i] < m_max[i]) {
				++levels[i];
				++assigned;
			}
		}
		assert(assigned == total);
		for(std::size_t i = 0; i < size(); ++i) {
			set(i, levels[i]);
		}
	}
	send();
}

std::uint8_t bulbs_group::get_brightness() {
	auto lock = std::lock_guard(m_mutex);
	prepare_status(true);
	if(size() == 0) {
		assert(false);
		return bulb::zero_brightness;
	}
	{
		auto sum = std::reduce(m_status.begin(), m_status.end(), 0U);
		auto max = std::reduce(m_max.begin(), m_max.end(), 0U);
		auto result = static_cast<std::uint8_t>(100 * sum / max);
		assert(result <= 100);
		return result;
	}
}

void bulbs_group::prepare_status(bool force_get) {
	if(force_get || (!m_send_time && clock::now() - m_last_set > timeout)) {
		for(std::size_t i = 0; i < m_members.size(); ++i) {
			m_status[i] = m_members[i].get();
			m_to_set[i] = false;
		}
	}
}

void bulbs_group::send() {
	if(m_send_time) {
		// Current status will be sent
		return;
	}
	auto now = clock::now();
	if(now - m_last_set > timeout) {
		send_status();
		return;
	}
	m_send_time = now + timeout;
	m_condition.notify_one();
}

void bulbs_group::send_status() {
	for(std::size_t i = 0; i < size(); ++i) {
		if(m_to_set[i]) {
			m_members[i].set(m_status[i]);
			m_to_set[i] = false;
		}
	}
	m_last_set = clock::now();
}

void bulbs_group::set(std::size_t index, std::uint8_t brightness) {
	m_status[index] = brightness;
	m_to_set[index] = true;
}
