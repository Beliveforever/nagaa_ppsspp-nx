#pragma once

#include "gbastation/switch/PspMenu.h"
#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

namespace WoPSP {
struct Preview {
	std::vector<unsigned char> pixels;
	std::atomic<bool> ready{false};
};

struct Point {
	int offset;
	double seconds;
	std::shared_ptr<Preview> image;
};

// The emulation thread never waits on the renderer. The queue runner consumes
// a ticket once, and publishes pixels only after that submission has retired.
inline std::weak_ptr<Preview> pendingPreview;
inline std::mutex previewMutex;
inline std::atomic<bool> captureRequested{false};
inline std::shared_ptr<Preview> RequestPreview() {
	auto image = std::make_shared<Preview>();
	std::lock_guard<std::mutex> guard(previewMutex);
	pendingPreview = image;
	captureRequested = true;
	return image;
}

inline std::shared_ptr<Preview> TakePreview() {
	if (!captureRequested.load(std::memory_order_relaxed)) return {};
	std::lock_guard<std::mutex> guard(previewMutex);
	captureRequested = false;
	return pendingPreview.lock();
}
} // namespace WoPSP
