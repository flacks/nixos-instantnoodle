// SPDX-License-Identifier: LGPL-2.1-or-later
#include "contrast_af.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>

using libcamera::ipa::soft::algorithms::ContrastAf;
using libcamera::ipa::soft::algorithms::ContrastAfMonitor;

static void checkSceneRecovery()
{
	ContrastAfMonitor monitor;
	assert(!monitor.observe(100, 512));

	// A failed blank scan must remain still until texture actually changes.
	monitor.reset(512);
	for (int i = 0; i < 1000; ++i)
		assert(!monitor.observe(0, 512));
	assert(!monitor.observe(10000, 512));
	assert(!monitor.observe(0, 512));
	for (int i = 0; i < 15; ++i)
		assert(!monitor.observe(1000, 512));
	assert(monitor.observe(1000, 512));
	assert(!monitor.observe(1000, 512));

	// Failed nonzero scenes can become either sharper or less textured.
	for (double changed : { 40.0, 200.0 }) {
		monitor.reset(430);
		for (int i = 0; i < 150; ++i)
			assert(!monitor.observe(100, 430));
		for (int i = 0; i < 15; ++i)
			assert(!monitor.observe(changed, 430));
		assert(monitor.observe(changed, 430));
	}

	// Old lens frames cannot establish a baseline or trigger recovery.
	monitor.reset(430);
	for (int i = 0; i < 300; ++i)
		assert(!monitor.observe(1e9, 904));
	for (int i = 0; i < 150; ++i)
		assert(!monitor.observe(100, 430));
	for (int i = 0; i < 8; ++i)
		assert(!monitor.observe(200, 430));
	assert(!monitor.observe(std::numeric_limits<double>::quiet_NaN(), 430));
	for (int i = 0; i < 15; ++i)
		assert(!monitor.observe(200, 430));
	assert(monitor.observe(200, 430));

	// A focused scene keeps the existing cooldown and sustained-loss policy.
	monitor.reset(430, 100.0);
	for (int i = 0; i < 120; ++i)
		assert(!monitor.observe(40, 430));
	for (int i = 0; i < 15; ++i)
		assert(!monitor.observe(40, 430));
	assert(monitor.observe(40, 430));

	// Median baseline acquisition rejects one corrupt sample after settling.
	monitor.reset(430);
	assert(!monitor.observe(1e9, 430));
	assert(!monitor.observe(1e9, 430));
	assert(!monitor.observe(100, 430));
	assert(!monitor.observe(1e9, 430));
	assert(!monitor.observe(100, 430));
	for (int i = 0; i < 1000; ++i)
		assert(!monitor.observe(100, 430));
}

static void simulate(ContrastAf &af, double peak, bool outliers = false)
{
	unsigned int frame = 0;
	while (af.state() == ContrastAf::State::Scanning && frame++ < 500) {
		const int position = af.position();
		assert(position >= 154 && position <= 1023);
		double score = 100 + 1000 * std::exp(-std::pow((position - peak) / 160, 2));
		if (outliers && frame % 3 == 0)
			score = 1e9;
		af.observe(score, position);
	}
	assert(frame < 500);
}

int main()
{
	checkSceneRecovery();
	ContrastAf af;
	assert(!af.start(1023, 154, 512));
	assert(!af.start(-1, 1023, 512));
	assert(!af.start(154, 1023, 1200));
	assert(af.start(154, 1023, 512));
	simulate(af, 735);
	assert(af.state() == ContrastAf::State::Focused);
	assert(std::abs(af.position() - 735) <= 25);
	// A quick preview/still reconfiguration can retain verified optical focus.
	assert(af.canResume(af.position(), std::chrono::milliseconds(500)));
	assert(!af.canResume(af.position() + 1, std::chrono::milliseconds(500)));
	assert(!af.canResume(af.position(), std::chrono::milliseconds(1000)));
	assert(!af.canResume(af.position(), std::chrono::milliseconds(-1)));

	// The end positions must be reachable; an integer step must not omit them.
	assert(af.start(154, 1023, 512));
	simulate(af, 1023);
	assert(af.state() == ContrastAf::State::Focused && af.position() == 1023);
	assert(af.start(154, 1023, 512));
	simulate(af, 154);
	assert(af.state() == ContrastAf::State::Focused && af.position() == 154);

	// A transient corrupt score must not win the scan.
	assert(af.start(154, 1023, 512));
	simulate(af, 430, true);
	assert(af.state() == ContrastAf::State::Focused);
	assert(std::abs(af.position() - 430) <= 25);

	// A blank or uniformly textured scene gives no evidence to move the lens.
	for (double score : { 0.0, 100.0 }) {
		assert(af.start(154, 1023, 512));
		for (int i = 0; af.state() == ContrastAf::State::Scanning && i < 500; ++i)
		af.observe(score, af.position());
		assert(af.state() == ContrastAf::State::Failed && af.position() == 512);
		assert(!af.canResume(512, std::chrono::milliseconds(0)));
	}

	// Frames from before a move cannot score the new position; stale input expires.
	assert(af.start(154, 1023, 512));
	for (int i = 0; i < 600; ++i)
		af.observe(1e9, 512);
	assert(af.state() == ContrastAf::State::Failed && af.position() == 512);

	// Cancel and a replacement scan invalidate all earlier progress.
	assert(af.start(154, 1023, 512));
	af.observe(100, af.position());
	af.cancel();
	af.observe(1e9, 154);
	assert(af.state() == ContrastAf::State::Idle && af.position() == 512);
	assert(!af.canResume(512, std::chrono::milliseconds(0)));
	assert(af.start(154, 1023, 600));
	simulate(af, 820);
	assert(af.state() == ContrastAf::State::Focused);
	assert(std::abs(af.position() - 820) <= 25);

	// Settling frames are ignored even when their scores are much stronger.
	assert(af.start(154, 1023, 512));
	int previous = -1;
	unsigned int atPosition = 0;
	while (af.state() == ContrastAf::State::Scanning) {
		int position = af.position();
		if (position != previous) {
			previous = position;
			atPosition = 0;
		}
		double score = atPosition++ < 2 ? 1e12
			: 100 + 1000 * std::exp(-std::pow((position - 600) / 160.0, 2));
		af.observe(score, position);
	}
	assert(af.state() == ContrastAf::State::Focused);
	assert(std::abs(af.position() - 600) <= 25);

	// Invalid samples and weak contrast must not report a successful focus.
	for (double bad : { -1.0, std::numeric_limits<double>::infinity(),
			    std::numeric_limits<double>::quiet_NaN() }) {
		assert(af.start(154, 1023, 512));
		for (int i = 0; i < 600; ++i)
			af.observe(bad, af.position());
		assert(af.state() == ContrastAf::State::Failed && af.position() == 512);
	}
	assert(af.start(154, 1023, 512));
	while (af.state() == ContrastAf::State::Scanning)
		af.observe(100 + (af.position() == 154 ? 5 : 0), af.position());
	assert(af.state() == ContrastAf::State::Failed && af.position() == 512);
	std::cout << "Contrast autofocus search, scene recovery and capture continuity checks pass\n";
}
