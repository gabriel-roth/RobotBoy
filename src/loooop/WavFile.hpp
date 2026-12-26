#pragma once
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

// Reading and writing WAV files a piece at a time, apart from Rack so the
// tests can reach it.
namespace loooop {

static_assert(std::endian::native == std::endian::little);

enum class WavError { None, CantOpen, NotWav, Unsupported, Empty };

struct FileCloser {
	void operator()(FILE* f) const { std::fclose(f); }
};
using File = std::unique_ptr<FILE, FileCloser>;

// How much goes to or from the drive at a time. MetaModule's default is tiny
// and slow.
constexpr size_t kFileBuffer = 16384;
inline File openFile(const std::string& path, const char* mode) {
	File f(std::fopen(path.c_str(), mode));
	if (f)
		std::setvbuf(f.get(), nullptr, _IOFBF, kFileBuffer);
	return f;
}

// 8- to 32-bit PCM and 32- or 64-bit float. Reads the first two channels.
class WavReader {
public:
	int channels = 0;        // 1 or 2, as read() gives them
	double rate = 0.0;
	uint64_t frames = 0;     // as many as the file really has
	bool isFloat = false;
	float peak = 0.f;        // a float file's own note of its peak, if it has one

	WavError open(const std::string& path) {
		*this = WavReader();
		file_ = openFile(path, "rb");
		if (!file_)
			return WavError::CantOpen;
		if (std::fseek(file_.get(), 0, SEEK_END) != 0)
			return WavError::CantOpen;
		const long end = std::ftell(file_.get());
		if (end <= 0)
			return end < 0 ? WavError::CantOpen : WavError::NotWav;
		const uint64_t size = uint64_t(end);
		uint8_t b[40];
		if (!at(0, b, 12) || std::memcmp(b, "RIFF", 4) || std::memcmp(b + 8, "WAVE", 4))
			return WavError::NotWav;

		uint64_t pos = 12, dataAt = 0, dataSize = 0;
		int format = 0, fileChannels = 0, bits = 0;
		// A chunk's size can be a lie, but each step still moves on
		for (int i = 0; i < 1000 && pos + 8 <= size && at(pos, b, 8); i++) {
			const uint64_t body = pos + 8, length = u32(b + 4);
			if (!std::memcmp(b, "fmt ", 4) && length >= 16) {
				const size_t n = std::min<uint64_t>(length, 40);
				if (!at(body, b, n))
					return WavError::NotWav;
				format = u16(b);
				if (format == 0xfffe && n >= 26)   // extensible: the real one is in its GUID
					format = u16(b + 24);
				fileChannels = u16(b + 2);
				rate = u32(b + 4);
				frameBytes_ = u16(b + 12);
				bits = u16(b + 14);
			}
			else if (!std::memcmp(b, "PEAK", 4) && length >= 16) {
				const size_t n = std::min<uint64_t>(length, 24);
				if (at(body, b, n))
					for (size_t k = 8; k + 8 <= n; k += 8) {
						float v;
						std::memcpy(&v, b + k, 4);
						if (std::isfinite(v))
							peak = std::max(peak, std::fabs(v));
					}
			}
			else if (!std::memcmp(b, "data", 4)) {
				dataAt = body;
				// A recorder that was cut off leaves 0 or a size past the end
				dataSize = length == 0 || length > size - body ? size - body : length;
				if (fileChannels)
					break;
			}
			pos = body + length + (length & 1);
		}
		if (!fileChannels || !dataAt)
			return WavError::NotWav;
		sampleBytes_ = frameBytes_ / fileChannels;
		isFloat = format == 3;
		const bool known = isFloat ? (bits == 32 && sampleBytes_ == 4) || (bits == 64 && sampleBytes_ == 8)
			: format == 1 && bits >= 8 && sampleBytes_ == (bits + 7) / 8 && sampleBytes_ <= 4;
		if (!known || frameBytes_ != sampleBytes_ * fileChannels || rate < 1000.0 || rate > 400000.0)
			return WavError::Unsupported;
		channels = std::min(fileChannels, 2);
		frames = dataSize / frameBytes_;
		if (frames == 0)
			return WavError::Empty;
		dataAt_ = dataAt;
		return rewind() ? WavError::None : WavError::CantOpen;
	}

	bool rewind() {
		left_ = frames;
		return std::fseek(file_.get(), long(dataAt_), SEEK_SET) == 0;
	}
	uint64_t left() const { return left_; }   // frames not read yet

	// As many frames as one read from the drive holds
	size_t chunk() const { return std::max<size_t>(1, kFileBuffer / frameBytes_); }

	// Up to n frames, interleaved, 1 at full scale. How many it got.
	size_t read(float* out, size_t n) {
		n = std::min<uint64_t>(n, left_);
		if (n == 0)
			return 0;
		raw_.resize(n * frameBytes_);
		const size_t got = std::fread(raw_.data(), frameBytes_, n, file_.get());
		left_ -= got;
		const uint8_t* p = raw_.data();
		for (size_t i = 0; i < got; i++, p += frameBytes_)
			for (int ch = 0; ch < channels; ch++)
				*out++ = sample(p + ch * sampleBytes_);
		return got;
	}

private:
	static uint32_t u16(const uint8_t* p) { return p[0] | p[1] << 8; }
	static uint32_t u32(const uint8_t* p) { return u16(p) | u16(p + 2) << 16; }
	bool at(uint64_t pos, uint8_t* b, size_t n) {
		return std::fseek(file_.get(), long(pos), SEEK_SET) == 0 && std::fread(b, 1, n, file_.get()) == n;
	}
	float sample(const uint8_t* p) const {
		if (isFloat) {
			float v;
			if (sampleBytes_ == 4)
				std::memcpy(&v, p, 4);
			else {
				double d;
				std::memcpy(&d, p, 8);
				v = float(d);
			}
			return std::isfinite(v) ? v : 0.f;
		}
		switch (sampleBytes_) {
			case 1: return (int(p[0]) - 128) * (1.f / 128.f);
			case 2: return int16_t(u16(p)) * (1.f / 32768.f);
			case 3: return int32_t(u16(p) << 8 | uint32_t(p[2]) << 24) * (1.f / 2147483648.f);
			default: return int32_t(u32(p)) * (1.f / 2147483648.f);
		}
	}

	File file_;
	uint64_t dataAt_ = 0, left_ = 0;
	size_t frameBytes_ = 0, sampleBytes_ = 0;
	std::vector<uint8_t> raw_;
};

// Stereo 32-bit float
class WavWriter {
public:
	// Everything the header needs is known at the start, so a file that gets
	// cut off can still be read.
	bool open(const std::string& path, uint32_t rate, uint32_t frames, float peak) {
		file_ = openFile(path, "wb");
		if (!file_)
			return false;
		const uint32_t bytes = frames * 8;
		std::vector<uint8_t> b;
		auto tag = [&](const char* t) { b.insert(b.end(), t, t + 4); };
		auto u16 = [&](uint32_t v) { b.push_back(v & 255); b.push_back(v >> 8 & 255); };
		auto u32 = [&](uint32_t v) { u16(v & 65535); u16(v >> 16); };
		tag("RIFF"); u32(4 + (8 + 18) + (8 + 4) + (8 + 24) + 8 + bytes); tag("WAVE");
		tag("fmt "); u32(18); u16(3); u16(2); u32(rate); u32(rate * 8); u16(8); u16(32); u16(0);
		tag("fact"); u32(4); u32(frames);
		tag("PEAK"); u32(24); u32(1); u32(0);
		for (int ch = 0; ch < 2; ch++) {
			uint32_t v;
			std::memcpy(&v, &peak, 4);
			u32(v); u32(0);
		}
		tag("data"); u32(bytes);
		return std::fwrite(b.data(), 1, b.size(), file_.get()) == b.size();
	}
	bool write(const float* interleaved, size_t frames) {
		return std::fwrite(interleaved, 8, frames, file_.get()) == frames;
	}
	// Whether it's all on the drive
	bool close() { return std::fclose(file_.release()) == 0; }

private:
	File file_;
};

} // namespace loooop
