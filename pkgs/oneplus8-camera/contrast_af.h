/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Bounded contrast search, independent of the sensor and lens transport. */
#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>

namespace libcamera::ipa::soft::algorithms {

class ContrastAf
{
public:
	enum class State { Idle, Scanning, Focused, Failed };

	bool start(int32_t minimum, int32_t maximum, int32_t current)
	{
		if (minimum < 0 || maximum > 65535 || maximum <= minimum ||
		    current < minimum || current > maximum)
			return false;

		minimum_ = minimum;
		maximum_ = maximum;
		fallback_ = current;
		coarseStep_ = std::max(1, (maximum - minimum) / 8);
		frames_ = 0;
		minimumScore_ = std::numeric_limits<double>::infinity();
		validatedScore_ = 0;
		state_ = State::Scanning;
		phase_ = Phase::Coarse;
		beginRange(minimum, maximum, coarseStep_);
		return true;
	}

	void cancel()
	{
		if (state_ == State::Scanning)
			position_ = fallback_;
		state_ = State::Idle;
	}

	/* The caller tags statistics with the position applied to that frame. */
	void observe(double score, int32_t appliedPosition)
	{
		if (state_ != State::Scanning)
			return;
		if (++frames_ > 240) {
			fail();
			return;
		}
		if (appliedPosition != position_ || !std::isfinite(score) || score < 0)
			return;
		if (settle_) {
			--settle_;
			return;
		}
		samples_[sampleCount_++] = score;
		if (sampleCount_ != samples_.size())
			return;
		std::sort(samples_.begin(), samples_.end());
		score = samples_[1];
		sampleCount_ = 0;

		if (phase_ == Phase::Validate) {
			if (score > minimumScore_ * 1.12 && score >= bestScore_ * 0.75) {
				validatedScore_ = score;
				state_ = State::Focused;
			} else {
				fail();
			}
			return;
		}
		if (phase_ == Phase::Coarse)
			minimumScore_ = std::min(minimumScore_, score);
		if (score > bestScore_) {
			bestScore_ = score;
			bestPosition_ = position_;
		}
		if (position_ < end_) {
			move(std::min(position_ + step_, end_));
			return;
		}

		if (phase_ == Phase::Coarse) {
			if (!(bestScore_ > minimumScore_ * 1.12)) {
				fail();
				return;
			}
			const int32_t center = bestPosition_;
			phase_ = Phase::Fine;
			beginRange(std::max(minimum_, center - coarseStep_),
				   std::min(maximum_, center + coarseStep_),
				   std::max(1, coarseStep_ / 5));
		} else {
			phase_ = Phase::Validate;
			move(bestPosition_);
		}
	}

	State state() const { return state_; }
	int32_t position() const { return position_; }
	double validatedScore() const { return validatedScore_; }
	bool canResume(int32_t appliedPosition, std::chrono::milliseconds inactiveFor) const
	{
		return state_ == State::Focused && appliedPosition == position_ &&
			inactiveFor >= std::chrono::milliseconds::zero() &&
			inactiveFor < std::chrono::seconds(1);
	}

private:
	enum class Phase { Coarse, Fine, Validate };

	void move(int32_t position)
	{
		position_ = position;
		settle_ = 2;
		sampleCount_ = 0;
	}

	void beginRange(int32_t start, int32_t end, int32_t step)
	{
		end_ = end;
		step_ = step;
		bestPosition_ = start;
		bestScore_ = 0;
		move(start);
	}

	void fail()
	{
		position_ = fallback_;
		state_ = State::Failed;
	}

	State state_ = State::Idle;
	Phase phase_ = Phase::Coarse;
	int32_t minimum_ = 0;
	int32_t maximum_ = 0;
	int32_t fallback_ = 0;
	int32_t position_ = 0;
	int32_t bestPosition_ = 0;
	int32_t coarseStep_ = 0;
	int32_t end_ = 0;
	int32_t step_ = 0;
	double bestScore_ = 0;
	double minimumScore_ = 0;
	double validatedScore_ = 0;
	unsigned int frames_ = 0;
	unsigned int settle_ = 0;
	unsigned int sampleCount_ = 0;
	std::array<double, 3> samples_{};
};

/* Watch a settled lens for a sustained scene change, without idle hunting. */
class ContrastAfMonitor
{
public:
	/* A failed scan learns its reference after the fallback move settles. */
	void reset(int32_t position, std::optional<double> reference = std::nullopt)
	{
		*this = ContrastAfMonitor{};
		if (reference && (!std::isfinite(*reference) || *reference < 0))
			reference.reset();
		position_ = position;
		reference_ = reference;
		focused_ = reference.has_value();
		settle_ = reference ? 0 : 2;
		cooldown_ = 120;
		armed_ = position >= 0;
	}

	bool observe(double score, int32_t appliedPosition)
	{
		if (!armed_)
			return false;
		if (appliedPosition != position_ || !std::isfinite(score) || score < 0) {
			changes_ = 0;
			return false;
		}
		const bool cooling = cooldown_ > 0;
		if (cooling)
			--cooldown_;
		if (settle_) {
			--settle_;
			return false;
		}
		if (!reference_) {
			samples_[sampleCount_++] = score;
			if (sampleCount_ == samples_.size()) {
				std::sort(samples_.begin(), samples_.end());
				reference_ = samples_[1];
			}
			return false;
		}
		if (cooling)
			return false;

		const bool changed = score < *reference_ * 0.65 ||
			(!focused_ && score > std::max(1.0, *reference_ * 1.5));
		if (!changed) {
			changes_ = 0;
			return false;
		}
		if (++changes_ < 16)
			return false;
		armed_ = false;
		return true;
	}

private:
	int32_t position_ = -1;
	std::optional<double> reference_;
	std::array<double, 3> samples_{};
	unsigned int sampleCount_ = 0;
	unsigned int settle_ = 0;
	unsigned int cooldown_ = 0;
	unsigned int changes_ = 0;
	bool focused_ = false;
	bool armed_ = false;
};

} /* namespace libcamera::ipa::soft::algorithms */
