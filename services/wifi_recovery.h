#pragma once

#include <stdint.h>

namespace wifi_recovery {

class Recovery {
public:
	enum class State : uint8_t { Stopped, Waiting, Scanning, Connecting, Online };
	enum class Action : uint8_t { None, ConnectPlain, ConnectHint, ConnectSelected, ConnectRanked, Scan, Cancel };
	enum class Selection : uint8_t { Off, Scan, Native };
	static constexpr uint32_t retry_min = 5000;
	static constexpr uint32_t retry_max = 60000;
	static constexpr uint32_t stable_ms = 30000;
	static constexpr uint32_t failure_grace_ms = 10000;
	static constexpr uint32_t hint_timeout_ms = 15000;
	static constexpr uint32_t plain_timeout_ms = 30000;
	static constexpr uint32_t update_hold_max = 60000;

	void start(uint32_t now, bool hint) {
		*this = Recovery();
		state_ = State::Waiting;
		since_ = offline_since_ = now;
		wait_ms_ = 100; // Allow the initial non-erasing disconnect to settle.
		hint_allowed_ = hint;
	}

	Action step(uint32_t now, bool online, bool linked, bool failed, bool blocked,
		Selection selection = Selection::Off) {
		const uint32_t elapsed = now - since_;
		switch (state_) {
		case State::Stopped:
			return Action::None;
		case State::Online:
			if (online) {
				if (elapsed >= stable_ms) next_delay_ = retry_min;
				return Action::None;
			}
			++disconnects_;
			offline_since_ = now;
			if (elapsed >= stable_ms) {
				next_delay_ = retry_min;
				wait(now, retry_min);
			} else if (attempt_ == Action::ConnectHint) {
				hint_allowed_ = false;
				wait(now, retry_min);
			} else if (enhanced_attempt()) {
				plain_next_ = true;
				backoff(now);
			} else backoff(now);
			return Action::Cancel;
		case State::Connecting:
			if (online) {
				if (connections_) last_outage_ms_ = now - offline_since_;
				state_ = State::Online;
				since_ = now;
				++connections_;
				return Action::None;
			}
			if (elapsed < attempt_timeout() &&
				(!failed || linked || elapsed < failure_grace_ms)) return Action::None;
			if (elapsed >= attempt_timeout()) ++timeouts_;
			else ++failures_;
			if (attempt_ == Action::ConnectHint) {
				hint_allowed_ = false;
				wait(now, retry_min);
			} else if (enhanced_attempt()) {
				plain_next_ = true;
				wait(now, retry_min);
			} else backoff(now);
			return Action::Cancel;
		case State::Scanning:
			return Action::None; // Adapter reports completion or timeout.
		case State::Waiting:
			if (elapsed < wait_ms_) return Action::None;
			// A late association belongs to the cancelled attempt, not a new one.
			if (linked) {
				backoff(now);
				return Action::Cancel;
			}
			if (blocked && uint32_t(now - offline_since_) < update_hold_max) return Action::None;
			if (selection == Selection::Scan && !plain_next_ && !scan_ready_) {
				state_ = State::Scanning;
				since_ = now;
				return Action::Scan;
			}
			state_ = State::Connecting;
			since_ = now;
			attempt_ = Action::ConnectPlain;
			if (!plain_next_) {
				if (selection == Selection::Native) attempt_ = Action::ConnectRanked;
				else if (selection == Selection::Scan && scan_ready_ && scan_target_) attempt_ = Action::ConnectSelected;
				else if (selection == Selection::Off && hint_allowed_) attempt_ = Action::ConnectHint;
			}
			plain_next_ = scan_ready_ = scan_target_ = false;
			++attempts_;
			return attempt_;
		}
		return Action::None;
	}

	void scan_finished(uint32_t now, bool target) {
		if (state_ != State::Scanning) return;
		scan_ready_ = true;
		scan_target_ = target;
		wait(now, 0);
	}

	void discard_scan_target() { scan_target_ = false; }
	Action current_attempt() const { return attempt_; }
	const char *attempt_name() const {
		switch (attempt_) {
		case Action::ConnectHint: return "hint";
		case Action::ConnectSelected: return "selected";
		case Action::ConnectRanked: return "ranked";
		case Action::ConnectPlain: return "plain";
		default: return "none";
		}
	}
	uint32_t online_age_ms(uint32_t now) const { return state_ == State::Online ? uint32_t(now - since_) : 0; }

	State state() const { return state_; }
	const char *status() const {
		switch (state_) {
		case State::Waiting: return "waiting";
		case State::Scanning: return "scanning";
		case State::Connecting: return "connecting";
		case State::Online: return "online";
		default: return "stopped";
		}
	}
	bool ever_online() const { return connections_ != 0; }
	bool hint_allowed() const { return hint_allowed_; }
	uint32_t attempts() const { return attempts_; }
	uint32_t timeouts() const { return timeouts_; }
	uint32_t failures() const { return failures_; }
	uint32_t disconnects() const { return disconnects_; }
	uint32_t connections() const { return connections_; }
	uint32_t last_outage_ms() const { return last_outage_ms_; }
	uint32_t retry_in_ms(uint32_t now) const {
		const uint32_t elapsed = now - since_;
		return state_ == State::Waiting && elapsed < wait_ms_ ? wait_ms_ - elapsed : 0;
	}
	uint32_t attempt_age_ms(uint32_t now) const {
		return state_ == State::Connecting ? uint32_t(now - since_) : 0;
	}

private:
	bool enhanced_attempt() const { return attempt_ == Action::ConnectSelected || attempt_ == Action::ConnectRanked; }
	uint32_t attempt_timeout() const {
		return attempt_ == Action::ConnectHint || attempt_ == Action::ConnectSelected ? hint_timeout_ms : plain_timeout_ms;
	}
	void wait(uint32_t now, uint32_t delay) {
		state_ = State::Waiting;
		since_ = now;
		wait_ms_ = delay;
	}
	void backoff(uint32_t now) {
		wait(now, next_delay_);
		next_delay_ = next_delay_ < retry_max / 2 ? next_delay_ * 2 : retry_max;
	}
	State state_ = State::Stopped;
	uint32_t since_ = 0, offline_since_ = 0, wait_ms_ = 0, next_delay_ = retry_min;
	bool hint_allowed_ = false, plain_next_ = false, scan_ready_ = false, scan_target_ = false;
	Action attempt_ = Action::None;
	uint32_t attempts_ = 0, timeouts_ = 0, failures_ = 0, disconnects_ = 0, connections_ = 0;
	uint32_t last_outage_ms_ = 0;
};

} // namespace wifi_recovery
