#pragma once
#include "ReelsLink.hpp"
#include "SlotFiles.hpp"
#include <array>
#include <cctype>
#include <functional>

// Reels' files: which slot has which, loading them, and saving recordings.
// Apart from Rack so the tests can reach it.
namespace loooop {

class ReelsFiles {
public:
	enum State { EMPTY, LOADING, READY, MISSING, BAD_FILE, NO_ROOM };
	struct Entry {
		std::string path;
		State state = EMPTY;
		double seconds = 0.0;   // once it's ready
	};
	struct Host {
		// Where recordings go, made if need be; "" when there's nowhere
		std::function<std::string()> saveFolder;
		std::function<std::vector<std::string>(const std::string&)> list;   // a folder's file names
		// Other places to look for a file that isn't where it was
		std::function<std::vector<std::string>(const std::string&)> elsewhere;
		std::function<void(const std::string&)> say;   // a message for the display
		std::function<void(const std::string&)> remove;   // deletes a file, only ever one it was writing
	};

	ReelsFiles(SlotBoard& board, size_t limit, Host host) : board_(board), limit_(limit), host_(std::move(host)) {}
	~ReelsFiles() {
		if (save_ == WRITING)
			host_.remove(savePath_);   // what there is of it
		if (take_)
			take_->release();
	}
	// On the background thread, before it ends: a recording being written is
	// finished, for where that doesn't take long.
	void finishWriting() {
		while (save_ == MEASURING || save_ == WRITING)
			saveStep();
	}

	// For the UI and the patch. These wait for the lock, which is held only
	// for a moment at a time.
	Entry entry(int i) const {
		Lock lock(*this);
		return entries_[i];
	}
	// Loads a file into a slot, or empties it with ""
	void set(int i, const std::string& path) {
		Lock lock(*this);
		change(i, path);
	}
	int firstEmpty() const {
		Lock lock(*this);
		return findEmpty();
	}
	// Fills the empty slots from a folder, in order of name
	void loadFolder(const std::string& path) {
		Lock lock(*this);
		folder_ = path;
	}

	// Loads the recording a patch was closed with, for a looper with none.
	// Again when the rate changes, in case it hasn't been recorded on since.
	void restoreLive(const std::string& path) {
		Lock lock(*this);
		livePath_ = path;
		liveRate_ = 0.f;
		board_.liveWaiting.store(!path.empty(), std::memory_order_release);
	}

	// The patch has another by now, or none
	void forgetLive() {
		Lock lock(*this);
		livePath_.clear();
		board_.liveWaiting.store(false, std::memory_order_release);
	}

	// The engine's; the files are loaded again when it changes
	void setRate(float rate) { rate_.store(rate, std::memory_order_relaxed); }

	// One small step of the work, on the background thread. Whether there's
	// more to do.
	bool step() {
		SharedBlock::sweep();
		tellNotice();
		const bool saved = saveStep();
		const bool restored = liveStep();
		const bool loaded = loadStep();
		return saved || restored || loaded;
	}

private:
	// On MetaModule the background thread can interrupt the UI while it has
	// the lock, so it only tries, and comes back later. The UI can wait.
	struct Lock {
		explicit Lock(const ReelsFiles& f) : flag(f.lock_) {
			while (flag.test_and_set(std::memory_order_acquire)) {
			}
		}
		~Lock() { flag.clear(std::memory_order_release); }
		std::atomic_flag& flag;
	};
	struct TryLock {
		explicit TryLock(const ReelsFiles& f) : flag(f.lock_), got(!flag.test_and_set(std::memory_order_acquire)) {}
		~TryLock() {
			if (got)
				flag.clear(std::memory_order_release);
		}
		explicit operator bool() const { return got; }
		std::atomic_flag& flag;
		const bool got;
	};

	static std::string nameOf(const std::string& path) {
		const size_t cut = path.find_last_of("/\\");
		return cut == std::string::npos ? path : path.substr(cut + 1);
	}
	static bool isWav(const std::string& name) {
		if (name.size() < 5 || name[0] == '.')
			return false;
		std::string end = name.substr(name.size() - 4);
		for (char& c : end)
			c = char(std::tolower((unsigned char) c));
		return end == ".wav";
	}

	// With the lock held
	int findEmpty() const {
		for (int i = 0; i < kReelsSlots; i++)
			if (entries_[i].state == EMPTY)
				return i;
		return -1;
	}
	void change(int i, const std::string& path, bool keepPosition = false) {
		entries_[i].path = path;
		entries_[i].state = path.empty() ? EMPTY : LOADING;
		entries_[i].seconds = 0.0;
		keepPosition_[i] = keepPosition;
		setLoading(i, !path.empty());
		board_.generation[i].fetch_add(1, std::memory_order_release);
	}
	void setLoading(int i, bool on) {
		if (on)
			board_.loading.fetch_or(1u << i, std::memory_order_release);
		else
			board_.loading.fetch_and(~(1u << i), std::memory_order_release);
	}
	uint32_t generation(int i) const { return board_.generation[i].load(std::memory_order_relaxed); }
	void deliver(int i, LoopSlot* slot, double rate) {
		entries_[i].state = READY;
		entries_[i].seconds = double(slot->length) / rate;
		slot->generation = generation(i);
		if (LoopSlot* old = board_.delivery[i].exchange(slot, std::memory_order_acq_rel))
			old->release();
		setLoading(i, false);
	}

	void tellNotice() {
		if (board_.notice.load(std::memory_order_relaxed) == SlotBoard::NOTICE_NONE)
			return;
		switch (board_.notice.exchange(SlotBoard::NOTICE_NONE, std::memory_order_relaxed)) {
			case SlotBoard::NOTHING_TO_SAVE: host_.say("NOTHING TO SAVE"); break;
			case SlotBoard::ALREADY_SAVED: host_.say("ALREADY SAVED"); break;
			case SlotBoard::TOO_LONG_TO_OVERDUB: host_.say("TOO LONG TO OVERDUB"); break;
			case SlotBoard::NO_FILES: host_.say("NO FILES LOADED"); break;
		}
	}

	// ---- LIVE, from the patch ----

	// Its memory isn't counted against the slots' limit: it goes back once the
	// looper has copied it.
	bool liveStep() {
		const float rate = rate_.load(std::memory_order_relaxed);
		if (rate <= 0.f)
			return false;
		{
			TryLock lock(*this);
			if (!lock)
				return true;
			if (rate != liveRate_ && !livePath_.empty()) {
				live_.begin(livePath_, rate, SIZE_MAX);
				liveRate_ = rate;
			}
		}
		if (!live_.busy())
			return false;
		const Step s = live_.step();
		if (s == Step::Done) {
			if (LoopSlot* old = board_.liveDelivery.exchange(live_.take(), std::memory_order_acq_rel))
				old->release();
		}
		else if (s == Step::Failed) {
			board_.liveWaiting.store(false, std::memory_order_release);
			host_.say("CAN'T READ LIVE");
		}
		return true;
	}

	// ---- Loading ----

	bool loadStep() {
		const float rate = rate_.load(std::memory_order_relaxed);
		if (rate <= 0.f)
			return false;
		{
			TryLock lock(*this);
			if (!lock)
				return true;
			if (const uint32_t mask = board_.toEmpty.exchange(0, std::memory_order_relaxed))
				for (int i = 0; i < kReelsSlots; i++)
					if (mask >> i & 1)
						change(i, "");
			if (!found_.empty())
				return fillFromFound();
			if (job_ >= 0 && (generation(job_) != jobGeneration_ || rate != jobRate_)) {
				loader_.cancel();
				job_ = -1;
			}
			if (job_ >= 0 && loaded_ != Step::More) {
				finishLoad();
				return true;
			}
			if (job_ < 0 && folder_.empty())
				return startLoad(rate);
			if (job_ < 0)
				toList_.swap(folder_);
		}
		if (!toList_.empty()) {
			listFolder();
			return true;
		}
		loaded_ = loader_.step();
		if (loaded_ == Step::Failed && loader_.error() == SlotLoader::CANT_OPEN && nextPlace()) {
			loader_.begin(places_[place_++], rate, limit_);
			loaded_ = Step::More;
		}
		return true;
	}

	// The current slot first, then the others in order. With the lock held.
	bool startLoad(float rate) {
		if (rate != loadedRate_) {
			for (int i = 0; i < kReelsSlots; i++)
				if (entries_[i].state == READY || entries_[i].state == NO_ROOM)
					change(i, std::string(entries_[i].path), true);
			loadedRate_ = rate;
		}
		// Files there was no room for, once something has gone
		if (LoopSlot::bytesUsed() < usedAtRefusal_) {
			usedAtRefusal_ = 0;
			for (int i = 0; i < kReelsSlots; i++)
				if (entries_[i].state == NO_ROOM)
					change(i, std::string(entries_[i].path), keepPosition_[i]);
		}
		const int current = board_.current.load(std::memory_order_relaxed);
		for (int k = -1; k < kReelsSlots; k++) {
			const int i = k < 0 ? current : k;
			if (i < 0 || entries_[i].state != LOADING)
				continue;
			job_ = i;
			jobGeneration_ = generation(i);
			jobRate_ = rate;
			jobPath_ = entries_[i].path;
			places_.clear();
			place_ = 0;
			looked_ = false;
			loaded_ = Step::More;
			loader_.begin(jobPath_, rate, limit_);
			return true;
		}
		return false;
	}
	bool nextPlace() {
		if (!looked_)
			places_ = host_.elsewhere(jobPath_);
		looked_ = true;
		return place_ < places_.size();
	}

	// With the lock held
	void finishLoad() {
		const int i = job_;
		job_ = -1;
		if (loaded_ == Step::Done) {
			LoopSlot* slot = loader_.take();
			if (place_ > 0)
				entries_[i].path = places_[place_ - 1];
			slot->keepPosition = keepPosition_[i];
			deliver(i, slot, jobRate_);
			return;
		}
		const SlotLoader::Error e = loader_.error();
		entries_[i].state = e == SlotLoader::NO_ROOM ? NO_ROOM : e == SlotLoader::CANT_OPEN ? MISSING : BAD_FILE;
		if (e == SlotLoader::NO_ROOM)
			usedAtRefusal_ = LoopSlot::bytesUsed();
		setLoading(i, false);
		host_.say((e == SlotLoader::NO_ROOM ? "NO ROOM: " : e == SlotLoader::CANT_OPEN ? "NOT FOUND: " : "CAN'T READ: ") + nameOf(jobPath_));
	}

	void listFolder() {
		std::string folder;
		folder.swap(toList_);
		std::vector<std::string> names;
		for (const std::string& n : host_.list(folder))
			if (isWav(n))
				names.push_back(n);
		std::sort(names.begin(), names.end(), [](const std::string& a, const std::string& b) {
			return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(), [](unsigned char x, unsigned char y) {
				return std::tolower(x) < std::tolower(y);
			});
		});
		if (names.empty())
			host_.say("NO WAV FILES THERE");
		if (folder.back() != '/' && folder.back() != '\\')
			folder += '/';
		for (const std::string& n : names)
			found_.push_back(folder + n);
	}
	// With the lock held. Files that are in a slot already stay there.
	bool fillFromFound() {
		size_t left = 0;
		for (const std::string& path : found_) {
			if (std::any_of(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.path == path; }))
				continue;
			const int i = findEmpty();
			if (i < 0)
				left++;
			else
				change(i, path);
		}
		found_.clear();
		if (left > 0)
			host_.say(std::to_string(left) + (left == 1 ? " FILE" : " FILES") + " LEFT OUT");
		return true;
	}

	// ---- Saving ----

	bool saveStep() {
		switch (save_) {
			case NOT_SAVING: {
				const uint32_t frames = board_.takeWanted.exchange(0, std::memory_order_acquire);
				if (frames == 0)
					return false;
				host_.say("SAVING");
				take_ = LoopTake::make(frames);
				if (!take_)
					return endSave("NOT ENOUGH MEMORY");
				take_->hold();
				board_.emptyTake.store(take_, std::memory_order_release);
				save_ = COPYING;
				return true;
			}
			case COPYING: {
				const int state = take_->state.load(std::memory_order_acquire);
				if (state == LoopTake::WAITING)
					return false;
				if (state == LoopTake::FAILED) {   // it's a different recording now
					take_->release();
					take_ = nullptr;
					save_ = NOT_SAVING;
					board_.saveResult.store(SlotBoard::SAVE_AGAIN, std::memory_order_release);
					return true;
				}
				version_ = take_->version;
				saver_.begin(take_);
				take_ = nullptr;
				save_ = MEASURING;
				return true;
			}
			case MEASURING:
				if (saver_.peakStep() == Step::Done) {
					saveRate_ = rate_.load(std::memory_order_relaxed);
					if (!openNext())
						return endSave("SAVE FAILED");
					save_ = WRITING;
				}
				return true;
			case WRITING: {
				const Step s = saver_.fileStep();
				if (s == Step::Failed) {
					host_.remove(savePath_);   // what there is of it
					return endSave("SAVE FAILED");
				}
				if (s == Step::Done)
					save_ = CHOOSING;
				return true;
			}
			case CHOOSING: {
				TryLock lock(*this);
				if (!lock)
					return true;
				saveSlot_ = findEmpty();
				const bool full = saveSlot_ < 0;
				if (!full && saveRate_ != rate_.load(std::memory_order_relaxed)) {
					change(saveSlot_, savePath_);   // load it at the new rate
					board_.savedVersion.store(version_, std::memory_order_relaxed);
					return endSave("SAVED " + nameOf(savePath_));
				}
				if (full || !saver_.openSlot(limit_)) {
					board_.savedVersion.store(version_, std::memory_order_relaxed);
					return endSave((full ? "SLOTS FULL. SAVED " : "NO ROOM. SAVED ") + nameOf(savePath_));
				}
				change(saveSlot_, savePath_);
				entries_[saveSlot_].state = READY;   // not one for the loader
				saveGeneration_ = generation(saveSlot_);
				save_ = FILLING;
				return true;
			}
			case FILLING:
				if (saver_.slotStep() == Step::Done)
					save_ = DELIVERING;
				return true;
			case DELIVERING: {
				TryLock lock(*this);
				return lock ? deliverSave() : true;
			}
		}
		return false;
	}
	bool deliverSave() {
		LoopSlot* slot = saver_.takeSlot();
		if (generation(saveSlot_) == saveGeneration_) {
			slot->takeVersion = version_;
			deliver(saveSlot_, slot, saveRate_);
		}
		else {   // the slot was given another file meanwhile
			slot->release();
			board_.savedVersion.store(version_, std::memory_order_relaxed);
		}
		return endSave("SAVED " + nameOf(savePath_));
	}
	bool endSave(const std::string& message) {
		saver_.cancel();
		if (take_)
			take_->release();
		take_ = nullptr;
		save_ = NOT_SAVING;
		board_.saveResult.store(SlotBoard::SAVE_OVER, std::memory_order_release);
		host_.say(message);
		return true;
	}
	// The next "Loop 001.wav" that isn't there. Never writes over a file.
	bool openNext() {
		const std::string folder = host_.saveFolder();
		if (folder.empty())
			return false;
		int last = 0;
		for (const std::string& n : host_.list(folder)) {
			int number = 0, end = 0;
			if (std::sscanf(n.c_str(), "Loop %d%n", &number, &end) == 1 && number > last && number < 1000000)
				last = number;
		}
		for (int tries = 0; tries < 100; tries++) {
			char name[32];
			std::snprintf(name, sizeof name, "Loop %03d.wav", ++last);
			const std::string path = folder + (folder.back() == '/' ? "" : "/") + name;
			if (openFile(path, "rb"))
				continue;
			savePath_ = path;
			return saver_.openFile(path, saveRate_);
		}
		return false;
	}

	SlotBoard& board_;
	const size_t limit_;
	Host host_;

	mutable std::atomic_flag lock_ = ATOMIC_FLAG_INIT;
	std::array<Entry, kReelsSlots> entries_;          // the lock's
	std::array<bool, kReelsSlots> keepPosition_{};    // the lock's
	std::string folder_;                             // the lock's
	std::string livePath_;                           // the lock's
	float liveRate_ = 0.f;                           // the lock's: what it was loaded at
	std::atomic<float> rate_{0.f};

	// The background thread's
	SlotLoader loader_, live_;
	Step loaded_ = Step::More;   // how far the job has got
	int job_ = -1;               // the slot being loaded
	uint32_t jobGeneration_ = 0;
	float jobRate_ = 0.f, loadedRate_ = 0.f;
	std::string jobPath_;
	std::vector<std::string> places_;
	size_t place_ = 0;
	bool looked_ = false;
	size_t usedAtRefusal_ = 0;         // memory, when a file last didn't fit
	std::string toList_;
	std::vector<std::string> found_;   // in a folder, to go to slots

	enum Save { NOT_SAVING, COPYING, MEASURING, WRITING, CHOOSING, FILLING, DELIVERING };
	Save save_ = NOT_SAVING;
	LoopTake* take_ = nullptr;
	TakeSaver saver_;
	std::string savePath_;
	float saveRate_ = 0.f;
	uint32_t version_ = 0, saveGeneration_ = 0;
	int saveSlot_ = -1;
};

} // namespace loooop
