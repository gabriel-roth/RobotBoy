#pragma once
#include "WavFile.hpp"
#include "dsp/LoopSlot.hpp"

// Turning WAV files into slots and recordings into files, a small step at a
// time: on MetaModule a step holds up the screen. Apart from Rack so the tests
// can reach it.
namespace loooop {

enum class Step { More, Done, Failed };

// Changes a file's sample rate: a windowed sinc, 32 zero crossings a side.
class Resampler {
public:
	// step: input frames per output frame
	void begin(double step, int channels) {
		step_ = step;
		channels_ = channels;
		cutoff_ = 0.94 / std::max(1.0, step);
		half_ = int(std::ceil(32.0 * std::max(1.0, step)));
		table_.assign(size_t(kPhases + 1) * 2 * half_, 0.f);
		rows_ = 0;
		restart();
	}
	void restart() {
		in_.clear();
		first_ = -half_;
		at_ = 0;
	}
	// Works out a few rows of the filter; true when there are no more
	bool prepare() {
		for (int i = 0; i < 4 && rows_ <= kPhases; i++, rows_++) {
			float* row = &table_[size_t(rows_) * 2 * half_];
			double sum = 0.0;
			for (int k = 0; k < 2 * half_; k++) {
				const double x = k - (half_ - 1) - double(rows_) / kPhases;
				const double w = x / half_, a = M_PI * x * cutoff_;
				const double v = (std::fabs(a) < 1e-9 ? 1.0 : std::sin(a) / a) * bessel(8.0 * std::sqrt(std::max(0.0, 1.0 - w * w)));
				row[k] = float(v);
				sum += v;
			}
			for (int k = 0; k < 2 * half_; k++)
				row[k] = float(row[k] / sum);
		}
		return rows_ > kPhases;
	}
	// The file's first and last frames stand in for what's before and after it
	void push(const float* frames, size_t n) {
		if (in_.empty())
			repeat(frames);
		in_.insert(in_.end(), frames, frames + n * channels_);
	}
	void finish() {
		const std::vector<float> last(in_.end() - channels_, in_.end());
		repeat(last.data());
		repeat(last.data());
	}
	// Up to n output frames from what has been pushed; how many
	size_t pull(float* out, size_t n) {
		const int64_t have = first_ + int64_t(in_.size() / channels_);
		size_t made = 0;
		int64_t base = 0;
		for (; made < n; made++, at_++) {
			const double t = double(at_) * step_;
			base = int64_t(t);
			if (base + half_ >= have)
				break;
			const double phase = (t - double(base)) * kPhases;
			const int row = int(phase);
			const float f = float(phase - row);
			const float* a = &table_[size_t(row) * 2 * half_];
			const float* b = a + 2 * half_;
			const float* x = &in_[size_t(base - (half_ - 1) - first_) * channels_];
			if (channels_ == 1) {
				float s = 0.f;
				for (int k = 0; k < 2 * half_; k++)
					s += x[k] * (a[k] + f * (b[k] - a[k]));
				*out++ = s;
			}
			else {
				float l = 0.f, r = 0.f;
				for (int k = 0; k < 2 * half_; k++) {
					const float c = a[k] + f * (b[k] - a[k]);
					l += x[2 * k] * c;
					r += x[2 * k + 1] * c;
				}
				*out++ = l;
				*out++ = r;
			}
		}
		// What's behind the filter is done with
		const int64_t gone = std::min(int64_t(double(at_) * step_) - half_ - first_, int64_t(in_.size() / channels_));
		if (gone > 8192 || (made < n && gone > 0)) {
			in_.erase(in_.begin(), in_.begin() + gone * channels_);
			first_ += gone;
		}
		return made;
	}

private:
	static constexpr int kPhases = 256;
	static double bessel(double x) {
		double sum = 1.0, term = 1.0;
		for (int k = 1; k < 30 && term > sum * 1e-9; k++) {
			term *= (x / (2 * k)) * (x / (2 * k));
			sum += term;
		}
		return sum;
	}
	void repeat(const float* frame) {
		const std::vector<float> copy(frame, frame + channels_);
		for (int i = 0; i < half_; i++)
			in_.insert(in_.end(), copy.begin(), copy.end());
	}

	double step_ = 1.0, cutoff_ = 1.0;
	int channels_ = 1, half_ = 32, rows_ = 0;
	std::vector<float> table_;   // a row for each fraction of a frame
	std::vector<float> in_;
	int64_t first_ = 0, at_ = 0;   // in_'s first frame; the next output frame
};

// A slot's samples and outline
class SlotFiller {
public:
	// Owns the slot until take()
	~SlotFiller() { reset(); }
	void reset() {
		if (slot_)
			slot_->release();
		slot_ = nullptr;
	}
	// scale: engine units per step
	bool begin(size_t frames, int channels, float scale, size_t limit) {
		reset();
		slot_ = LoopSlot::make(frames, channels, limit);
		if (!slot_)
			return false;
		slot_->scale = scale;
		filled_ = drawn_ = 0;
		over_ = false;
		peak_ = 0;
		return true;
	}
	void put(const float* v, size_t frames) {
		frames = std::min(frames, slot_->length - filled_);
		int16_t* out = &slot_->samples[filled_ * slot_->channels];
		const float inverse = 1.f / slot_->scale;
		for (size_t i = 0; i < frames * slot_->channels; i++) {
			const float x = v[i] * inverse;
			const float c = x < 32767.f ? (x > -32768.f ? x : -32768.f) : x == x ? 32767.f : 0.f;
			over_ |= std::fabs(x - c) > 1.f;
			out[i] = int16_t(c < 0.f ? c - 0.5f : c + 0.5f);
		}
		filled_ += frames;
	}
	size_t room() const { return slot_->length - filled_; }
	bool wentOver() const { return over_; }
	// Silence for whatever a file didn't have after all
	void padStep() {
		const size_t n = std::min<size_t>(room(), 32768);
		std::fill_n(&slot_->samples[filled_ * slot_->channels], n * slot_->channels, int16_t(0));
		filled_ += n;
	}
	// Once full: the outline, some columns at a time. True when it's done.
	bool outlineStep() {
		constexpr size_t kColumns = LoopOutline::kColumns;
		size_t budget = 32768;
		while (drawn_ < kColumns) {
			const size_t a = uint64_t(drawn_) * slot_->length / kColumns;
			const size_t b = std::max<size_t>(a + 1, uint64_t(drawn_ + 1) * slot_->length / kColumns);
			// A long loop's column takes several steps
			if (at_ < a)
				at_ = a;
			if (at_ == a)
				for (int ch = 0; ch < 2; ch++) {
					lo_[drawn_][ch] = 32767;
					hi_[drawn_][ch] = -32768;
				}
			const size_t end = std::min(b, at_ + budget);
			for (int ch = 0; ch < 2; ch++) {
				const int16_t* p = &slot_->samples[at_ * slot_->channels + (slot_->channels == 2 ? ch : 0)];
				int lo = lo_[drawn_][ch], hi = hi_[drawn_][ch];
				for (size_t i = at_; i < end; i++, p += slot_->channels) {
					lo = std::min<int>(lo, *p);
					hi = std::max<int>(hi, *p);
				}
				lo_[drawn_][ch] = int16_t(lo);
				hi_[drawn_][ch] = int16_t(hi);
				peak_ = std::max({peak_, -lo, hi});
			}
			budget -= end - at_;
			at_ = end;
			if (at_ < b)
				return false;
			drawn_++;
			// Loops shorter than the outline use a sample in several columns
			at_ = uint64_t(drawn_) * slot_->length / kColumns;
			if (budget == 0)
				return false;
		}
		LoopOutline& o = slot_->outline;
		o.peak = peak_ * slot_->scale;
		const float k = peak_ > 0 ? 127.f / peak_ : 0.f;
		for (size_t c = 0; c < kColumns; c++)
			for (int ch = 0; ch < 2; ch++) {
				o.columns[c].lo[ch] = int8_t(std::lround(lo_[c][ch] * k));
				o.columns[c].hi[ch] = int8_t(std::lround(hi_[c][ch] * k));
			}
		return true;
	}
	void startOutline() { drawn_ = at_ = 0; }
	LoopSlot* take() {
		LoopSlot* s = slot_;
		slot_ = nullptr;
		return s;
	}
	const LoopSlot* slot() const { return slot_; }

private:
	LoopSlot* slot_ = nullptr;
	size_t filled_ = 0, drawn_ = 0, at_ = 0;
	bool over_ = false;
	int peak_ = 0;
	int16_t lo_[LoopOutline::kColumns][2], hi_[LoopOutline::kColumns][2];
};

// A WAV file to a slot at the engine's rate
class SlotLoader {
public:
	enum Error { NONE, CANT_OPEN, NOT_WAV, UNSUPPORTED, EMPTY, NO_ROOM };

	void begin(const std::string& path, double rate, size_t limit) {
		path_ = path;
		rate_ = rate;
		limit_ = limit;
		stage_ = OPEN;
		error_ = NONE;
	}
	bool busy() const { return stage_ != IDLE; }
	Error error() const { return error_; }
	// Forgets the file and frees what it had
	void cancel() {
		close();
		filler_.reset();
	}
	// Done: take() has the slot
	Step step() {
		try {
			return advance();
		}
		catch (std::bad_alloc&) {
			return fail(NO_ROOM);
		}
	}
	LoopSlot* take() { return filler_.take(); }

private:
	enum Stage { IDLE, OPEN, FILTER, SCAN, FILL, PAD, OUTLINE };
	static constexpr size_t kPull = 4096;

	void close() {
		stage_ = IDLE;
		reader_ = WavReader();
		std::vector<float>().swap(buffer_);
		resampler_ = Resampler();
	}

	Step fail(Error e) {
		cancel();
		error_ = e;
		return Step::Failed;
	}

	Step advance() {
		switch (stage_) {
			case IDLE: return Step::Failed;
			case OPEN: {
				switch (reader_.open(path_)) {
					case WavError::CantOpen: return fail(CANT_OPEN);
					case WavError::NotWav: return fail(NOT_WAV);
					case WavError::Unsupported: return fail(UNSUPPORTED);
					case WavError::Empty: return fail(EMPTY);
					case WavError::None: break;
				}
				resampling_ = std::fabs(reader_.rate / rate_ - 1.0) > 1e-6;
				const double frames = resampling_ ? std::max(1.0, std::round(reader_.frames * (rate_ / reader_.rate))) : double(reader_.frames);
				if (frames > 1e9)
					return fail(NO_ROOM);
				length_ = size_t(frames);
				scanned_ = false;
				scan_ = 0.f;
				// Refused before any of it is read
				if (!startFill())
					return fail(NO_ROOM);
				if (resampling_)
					resampler_.begin(reader_.rate / rate_, reader_.channels);
				stage_ = resampling_ ? FILTER : needsScan() ? SCAN : FILL;
				return Step::More;
			}
			case FILTER:
				if (resampler_.prepare())
					stage_ = needsScan() ? SCAN : FILL;
				return Step::More;
			case SCAN: {   // a float file that doesn't say how loud it gets
				const size_t n = readChunk();
				for (size_t i = 0; i < n * reader_.channels; i++)
					scan_ = std::max(scan_, std::fabs(buffer_[i]));
				if (n > 0)
					return Step::More;
				if (reader_.left() > 0)
					return fail(CANT_OPEN);
				scanned_ = true;
				return restartFill();
			}
			case FILL: {
				if (!resampling_) {
					const size_t n = readChunk();
					filler_.put(buffer_.data(), n);
					if (n == 0)
						stage_ = PAD;
				}
				else {
					buffer_.resize(kPull * reader_.channels);
					const size_t n = resampler_.pull(buffer_.data(), kPull);
					filler_.put(buffer_.data(), n);
					if (filler_.room() == 0)
						stage_ = PAD;
					else if (n < kPull) {
						if (ended_)
							stage_ = PAD;
						else if (const size_t got = readChunk())
							resampler_.push(buffer_.data(), got);
						else if (reader_.left() == 0) {
							resampler_.finish();
							ended_ = true;
						}
						else
							return fail(CANT_OPEN);
					}
				}
				// Its own note of the peak was wrong
				if (filler_.wentOver() && reader_.isFloat && !scanned_) {
					if (!reader_.rewind())
						return fail(CANT_OPEN);
					stage_ = SCAN;
				}
				return Step::More;
			}
			case PAD:
				if (reader_.left() > 0 && !resampling_)   // the drive has gone
					return fail(CANT_OPEN);
				if (filler_.room() > 0) {
					filler_.padStep();
					return Step::More;
				}
				filler_.startOutline();
				stage_ = OUTLINE;
				return Step::More;
			case OUTLINE: {
				if (!filler_.outlineStep())
					return Step::More;
				close();
				return Step::Done;
			}
		}
		return Step::Failed;
	}

	bool needsScan() const { return reader_.isFloat && reader_.peak <= 0.f && !scanned_; }
	bool startFill() {
		ended_ = false;
		// Resampling can go a little past the file's peak
		const float headroom = resampling_ ? 1.1f : 1.f;
		float scale = headroom / 32768.f;
		if (reader_.isFloat) {
			const float peak = scanned_ ? scan_ : reader_.peak;
			scale = std::max(peak, 1e-6f) * headroom / 32767.f;
		}
		return filler_.begin(length_, reader_.channels, scale, limit_);
	}
	Step restartFill() {
		filler_.reset();
		if (!reader_.rewind())
			return fail(CANT_OPEN);
		if (!startFill())
			return fail(NO_ROOM);
		resampler_.restart();
		stage_ = FILL;
		return Step::More;
	}
	size_t readChunk() {
		const size_t n = reader_.chunk();
		buffer_.resize(n * reader_.channels);
		return reader_.read(buffer_.data(), n);
	}

	std::string path_;
	double rate_ = 48000.0;
	size_t limit_ = 0;
	Stage stage_ = IDLE;
	Error error_ = NONE;
	WavReader reader_;
	Resampler resampler_;
	SlotFiller filler_;
	std::vector<float> buffer_;
	size_t length_ = 0;
	bool resampling_ = false, scanned_ = false, ended_ = false;
	float scan_ = 0.f;
};

// A copy of a looper's recording to a file, then to a slot
class TakeSaver {
public:
	~TakeSaver() { cancel(); }
	// Takes over the caller's reference to the take
	void begin(LoopTake* take) {
		cancel();
		take_ = take;
		stage_ = PEAK;
		at_ = 0;
		peak_ = 0.f;
	}
	void cancel() {
		if (take_)
			take_->release();
		take_ = nullptr;
		file_ = WavWriter();
		filler_.reset();
		stage_ = IDLE;
	}
	bool busy() const { return stage_ != IDLE; }

	// How loud it gets, which both need first
	Step peakStep() {
		const size_t end = std::min(at_ + 32768, 2 * take_->length);
		for (; at_ < end; at_++) {
			const float v = std::fabs(take_->samples[at_]);
			if (v > peak_ && std::isfinite(v))
				peak_ = v;
		}
		if (at_ < 2 * take_->length)
			return Step::More;
		at_ = 0;
		stage_ = READY;
		return Step::Done;
	}
	bool openFile(const std::string& path, double rate) {
		at_ = 0;
		return file_.open(path, uint32_t(std::lround(rate)), uint32_t(take_->length), peak_);
	}
	Step fileStep() {
		const size_t n = std::min<size_t>(kFileBuffer / 8, take_->length - at_);
		if (!file_.write(&take_->samples[2 * at_], n)) {
			file_ = WavWriter();
			return Step::Failed;
		}
		at_ += n;
		if (at_ < take_->length)
			return Step::More;
		at_ = 0;
		return file_.close() ? Step::Done : Step::Failed;
	}
	// False when there's no room for it
	bool openSlot(size_t limit) {
		at_ = 0;
		outlining_ = false;
		return filler_.begin(take_->length, 2, std::max(peak_, 1e-6f) / 32767.f, limit);
	}
	Step slotStep() {
		if (outlining_)
			return filler_.outlineStep() ? Step::Done : Step::More;
		const size_t n = std::min<size_t>(16384, take_->length - at_);
		filler_.put(&take_->samples[2 * at_], n);
		at_ += n;
		if (at_ == take_->length) {
			filler_.startOutline();
			outlining_ = true;
		}
		return Step::More;
	}
	LoopSlot* takeSlot() { return filler_.take(); }
	uint32_t version() const { return take_->version; }

private:
	enum Stage { IDLE, PEAK, READY };
	Stage stage_ = IDLE;
	LoopTake* take_ = nullptr;
	size_t at_ = 0;
	float peak_ = 0.f;
	bool outlining_ = false;
	WavWriter file_;
	SlotFiller filler_;
};

} // namespace loooop
