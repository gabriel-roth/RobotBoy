#pragma once
#include "ExpanderLink.hpp"
#include "dsp/LoopEngine.hpp"

// How Reels and a looper talk, and Reels' half of choosing slots. Apart from
// Rack so the tests can reach it.
namespace loooop {

constexpr int kReelsSlots = 8;

// SELECT covers the slots with a file, a bit each in `filled`
inline int countSlots(uint32_t filled) {
	int n = 0;
	for (int i = 0; i < kReelsSlots; i++)
		n += filled >> i & 1;
	return n;
}
// The nth of them, 0-based, or -1
inline int nthSlot(uint32_t filled, int n) {
	for (int i = 0; i < kReelsSlots; i++)
		if ((filled >> i & 1) && n-- == 0)
			return i;
	return -1;
}
// Where a knob from 0 to 1 points among them, 0-based
inline float slotAt(uint32_t filled, float knob) {
	return knob * float(std::max(countSlots(filled) - 1, 0));
}

// Hands one item at a time from one thread to another
template <class T>
class Mailbox {
public:
	bool full() const { return full_.load(std::memory_order_acquire); }
	bool post(const T& item) {
		if (full())
			return false;
		item_ = item;
		full_.store(true, std::memory_order_release);
		return true;
	}
	bool take(T& item) {
		if (!full())
			return false;
		item = item_;
		full_.store(false, std::memory_order_release);
		return true;
	}

private:
	std::atomic<bool> full_{false};
	T item_{};
};

struct ReelsOrder {
	enum Kind { PLAY, ADOPT, COPY, RESTORE };
	Kind kind = PLAY;
	LoopSlot* slot = nullptr;   // PLAY: nullptr is the looper's own recording
	LoopTake* take = nullptr;
	LoopEngine::Arrive arrive = LoopEngine::Arrive::Restart;
	uint32_t number = 0;
	uint32_t replaces = 0;      // RESTORE: LoopEngine::restoreTake's
	void drop() {
		if (slot)
			slot->release();
		if (take)
			take->release();
	}
};

// The link (see LooperExpander)
struct ReelsLink : LooperExpander {
	// Reels to the looper. Each order carries its own reference to its block.
	Mailbox<ReelsOrder> orders;
	// The looper to Reels, every control block
	std::atomic<uint32_t> done{0};       // the last order carried out; written last
	std::atomic<uint32_t> playing{0};    // slot ids, as LoopEngine gives them
	std::atomic<uint32_t> waiting{LoopEngine::kNoSlot};
	std::atomic<uint32_t> takeFrames{0}, takeVersion{0};
	std::atomic<bool> recording{false};
	std::atomic<uint32_t> refusals{0};   // of Record, on a slot too long for it
	std::atomic<uint32_t> session{0};    // one more each time a looper takes it on
	std::atomic<bool> served{false};     // Reels clears it to see

	~ReelsLink() override {
		ReelsOrder o;
		if (orders.take(o))
			o.drop();
	}
};

// The looper's half
class ReelsServer {
public:
	// Every control block. found: the Reels attached, if any.
	void serve(LoopEngine& engine, ReelsLink* found) {
		if (found != link_) {
			// Without the Reels they came from, the slots go
			engine.playLive(LoopEngine::Arrive::Restart);
			if (found) {
				found->refusals.store(engine.recordRefusals(), std::memory_order_relaxed);
				found->session.fetch_add(1, std::memory_order_relaxed);   // before the rest
			}
			link_ = found;
		}
		if (!found) {
			if (easing_ > 0)
				--easing_;
			return;
		}
		easing_ = kEasing;
		ReelsOrder o;
		uint32_t number = found->done.load(std::memory_order_relaxed);
		if (found->orders.take(o)) {
			number = o.number;
			switch (o.kind) {
				case ReelsOrder::PLAY:
					if (o.slot)
						engine.playSlot(o.slot, o.arrive);
					else
						engine.playLive(o.arrive);
					break;
				case ReelsOrder::ADOPT: engine.adoptSlot(o.slot); break;
				case ReelsOrder::COPY: engine.copyTake(o.take); break;
				case ReelsOrder::RESTORE: engine.restoreTake(o.slot, o.replaces); break;
			}
		}
		found->playing.store(engine.playingSlot(), std::memory_order_release);
		found->waiting.store(engine.waitingSlot(), std::memory_order_release);
		found->takeFrames.store(uint32_t(engine.takeLength()), std::memory_order_relaxed);
		found->takeVersion.store(engine.takeVersion(), std::memory_order_release);
		found->recording.store(engine.isRecording(), std::memory_order_relaxed);
		found->refusals.store(engine.recordRefusals(), std::memory_order_relaxed);
		found->served.store(true, std::memory_order_relaxed);
		found->done.store(number, std::memory_order_release);
	}
	// Whether the engine needs its fades, while attached and for a moment after
	bool active() const { return easing_ > 0; }

private:
	static constexpr int kEasing = 100;   // control blocks
	const ReelsLink* link_ = nullptr;
	int easing_ = 0;
};

// Reels' slots as its other threads and its audio thread share them. Files are
// ReelsFiles' business (ReelsFiles.hpp).
struct SlotBoard {
	// Another thread's: one more each time a slot's file changes, and
	// whether it's on its way (cleared only once it's delivered, or has failed)
	std::array<std::atomic<uint32_t>, kReelsSlots> generation{};
	std::atomic<uint32_t> loading{0};   // a bit each
	std::array<std::atomic<LoopSlot*>, kReelsSlots> delivery{};
	std::atomic<LoopTake*> emptyTake{nullptr};   // for a recording to be saved
	std::atomic<uint32_t> savedVersion{0};       // saved, but with no slot for it
	enum SaveResult { SAVE_NONE, SAVE_OVER, SAVE_AGAIN };
	std::atomic<int> saveResult{SAVE_NONE};
	std::atomic<int> restore{kNoRestore};        // a patch's current slot, -1 for TAKE
	static constexpr int kNoRestore = -2;
	// TAKE as the patch kept it: on its way from when its file is asked for
	// until a looper has it, or it couldn't be loaded. liveId is the last one
	// a looper was given.
	std::atomic<LoopSlot*> liveDelivery{nullptr};
	std::atomic<bool> liveWaiting{false};
	std::atomic<uint32_t> liveId{0};

	// The audio thread's
	std::atomic<uint32_t> loaded{0};             // a bit each
	std::atomic<uint32_t> filled{0};             // those, and the ones on their way
	std::atomic<int> current{-1};
	std::atomic<bool> switching{false};          // to it, once it's loaded or the loop ends
	std::atomic<uint32_t> toEmpty{0};            // slots to empty, a bit each
	std::atomic<uint32_t> takeWanted{0};         // frames of room for a recording
	enum Notice { NOTICE_NONE, NOTHING_TO_SAVE, ALREADY_SAVED, TOO_LONG_TO_OVERDUB, NO_FILES };
	std::atomic<int> notice{NOTICE_NONE};
	std::atomic<bool> saving{false};
	std::atomic<bool> unsaved{false};            // TAKE holds something no file does

	~SlotBoard() {
		if (LoopSlot* s = liveDelivery.load())
			s->release();
		for (auto& d : delivery)
			if (LoopSlot* s = d.load())
				s->release();
		if (LoopTake* t = emptyTake.load())
			t->release();
	}
};

// Which slot the looper plays, for the audio thread, at control rate
class ReelsDeck {
public:
	using Arrive = LoopEngine::Arrive;

	explicit ReelsDeck(SlotBoard& board) : board_(board) {}
	~ReelsDeck() {
		for (LoopSlot* s : loaded_)
			if (s)
				s->release();
	}

	void live() { target_ = -1; }
	// A slot that's still loading is played when it's ready
	void select(int i) {
		if (loaded_[i] || (board_.loading.load(std::memory_order_relaxed) >> i & 1))
			target_ = i;
	}
	// The next loaded slot either way, around the end. TAKE is before the first
	// and after the last.
	void step(int by) {
		int i = target_ >= 0 ? target_ : by > 0 ? -1 : kReelsSlots;
		for (int n = 0; n < kReelsSlots; n++) {
			i = (i + by + kReelsSlots) % kReelsSlots;
			if (loaded_[i]) {
				target_ = i;
				return;
			}
		}
		say(SlotBoard::NO_FILES);
	}
	// Any loaded slot but the current one, from a random 32-bit number
	void shuffle(uint32_t r) {
		int others[kReelsSlots], n = 0;
		for (int i = 0; i < kReelsSlots; i++)
			if (loaded_[i] && i != target_)
				others[n++] = i;
		if (n > 0)
			target_ = others[(uint64_t(r) * uint32_t(n)) >> 32];
		else if (target_ < 0)
			say(SlotBoard::NO_FILES);
	}
	// Empties the current slot and moves on
	void empty() {
		const int gone = target_;
		if (gone < 0)
			return;
		target_ = -1;
		for (int k = 1; k < kReelsSlots && target_ < 0; k++)
			if (loaded_[(gone + k) % kReelsSlots])
				target_ = (gone + k) % kReelsSlots;
		board_.toEmpty.fetch_or(1u << gone, std::memory_order_relaxed);
	}
	void save(const ReelsLink& link) {
		if (saving_ != IDLE)
			return;
		const uint32_t version = link.takeVersion.load(std::memory_order_relaxed);
		if (link.recording.load(std::memory_order_relaxed))
			saving_ = ASKED;
		else if (link.takeFrames.load(std::memory_order_relaxed) == 0)
			say(SlotBoard::NOTHING_TO_SAVE);
		else if (isSaved(version))
			say(SlotBoard::ALREADY_SAVED);
		else
			saving_ = ASKED;
	}

	// Every control block, after the controls. attached: a looper answers.
	void update(ReelsLink& link, bool attached, Arrive arrive) {
		const int restore = board_.restore.exchange(SlotBoard::kNoRestore, std::memory_order_acquire);
		if (restore != SlotBoard::kNoRestore)
			target_ = restore;
		// Before the deliveries, as a slot no longer loading has been delivered,
		// and after, as a slot let go of may be on its way again
		uint32_t loading = board_.loading.load(std::memory_order_acquire);
		for (int i = 0; i < kReelsSlots; i++)
			collect(i);
		loading |= board_.loading.load(std::memory_order_acquire);
		const bool failed = target_ >= 0 && !loaded_[target_] && !(loading >> target_ & 1);

		if (attached) {
			follow(link);
			if (failed && target_ >= 0 && !loaded_[target_])
				target_ = indexOf(asked_);   // empty, or it couldn't be loaded
			restoreLive(link);
			keepSaving(link);
			// One order at a time, a saved recording's slot first
			if (adopting_ >= 0 && !link.orders.full()) {
				LoopSlot* s = loaded_[adopting_];
				if (s && s->takeVersion && link.session.load(std::memory_order_relaxed) == copiedFrom_)
					order(link, {ReelsOrder::ADOPT, hold(s)});
				adopting_ = -1;
			}
			const uint32_t want = target_ < 0 ? 0 : loaded_[target_] ? loaded_[target_]->id : asked_;
			if (want != asked_ && !link.orders.full()) {
				LoopSlot* s = target_ < 0 ? nullptr : loaded_[target_];
				order(link, {ReelsOrder::PLAY, hold(s), nullptr, s && s->keepPosition ? Arrive::Keep : arrive});
				asked_ = want;
			}
		}
		else if (failed)
			target_ = -1;

		uint32_t mask = 0;
		for (int i = 0; i < kReelsSlots; i++)
			mask |= uint32_t(loaded_[i] != nullptr) << i;
		board_.loaded.store(mask, std::memory_order_relaxed);
		board_.filled.store(mask | loading, std::memory_order_relaxed);
		board_.current.store(target_, std::memory_order_relaxed);
		board_.switching.store(attached && (link.waiting.load(std::memory_order_relaxed) != LoopEngine::kNoSlot
			|| (target_ >= 0 && !loaded_[target_])), std::memory_order_relaxed);
		board_.saving.store(saving_ != IDLE, std::memory_order_relaxed);
		board_.unsaved.store(attached && link.takeFrames.load(std::memory_order_relaxed) > 0
			&& !isSaved(link.takeVersion.load(std::memory_order_relaxed)), std::memory_order_relaxed);
	}

private:
	enum Saving { IDLE, ASKED, WAITING_FOR_ROOM, COPYING };

	static LoopSlot* hold(LoopSlot* s) {
		if (s)
			s->hold();
		return s;
	}
	void say(SlotBoard::Notice n) { board_.notice.store(n, std::memory_order_relaxed); }
	bool isSaved(uint32_t version) const {
		return version != 0 && board_.savedVersion.load(std::memory_order_relaxed) == version;
	}
	void order(ReelsLink& link, ReelsOrder o) {
		o.number = ++number_;
		link.orders.post(o);
	}
	int indexOf(uint32_t id) const {
		for (int i = 0; i < kReelsSlots; i++)
			if (loaded_[i] && loaded_[i]->id == id)
				return i;
		return -1;
	}

	// Lets go of a slot whose file has changed, and takes in a new one
	void collect(int i) {
		const uint32_t generation = board_.generation[i].load(std::memory_order_acquire);
		if (loaded_[i] && loaded_[i]->generation != generation) {
			loaded_[i]->release();
			loaded_[i] = nullptr;
		}
		if (!board_.delivery[i].load(std::memory_order_relaxed))
			return;
		LoopSlot* s = board_.delivery[i].exchange(nullptr, std::memory_order_acquire);
		if (!s)
			return;
		if (loaded_[i])
			loaded_[i]->release();
		loaded_[i] = s;
		if (s->takeVersion)
			adopting_ = i;
	}

	// Takes note of what the looper has done by itself: Record on a slot and
	// Clear both go to the recording.
	void follow(ReelsLink& link) {
		const bool upToDate = link.done.load(std::memory_order_acquire) == number_;
		const uint32_t waiting = link.waiting.load(std::memory_order_acquire);
		const uint32_t playing = link.playing.load(std::memory_order_acquire);
		const uint32_t version = link.takeVersion.load(std::memory_order_acquire);
		const uint32_t refusals = link.refusals.load(std::memory_order_relaxed);
		// Read last: if any of those came from a new looper, so does this
		const uint32_t session = link.session.load(std::memory_order_relaxed);
		if (session != session_) {   // it hasn't heard of any slot yet
			session_ = session;
			asked_ = 0;
			version_ = 0;
			held_ = false;
			refusals_ = refusals;
			board_.savedVersion.store(0, std::memory_order_relaxed);
			return;
		}
		if (refusals != refusals_)
			say(SlotBoard::TOO_LONG_TO_OVERDUB);
		refusals_ = refusals;
		if (!upToDate)
			return;   // it hasn't got to the last order yet
		if (restoring_) {   // a new recording, but not one just made
			restoring_ = false;
			board_.liveWaiting.store(false, std::memory_order_release);
			version_ = version;
		}
		const uint32_t now = waiting != LoopEngine::kNoSlot ? waiting : playing;
		// Recording and Clear also call off a slot that's still loading. An empty
		// looper made ready for a new sample rate doesn't.
		const bool holds = link.recording.load(std::memory_order_relaxed)
			|| link.takeFrames.load(std::memory_order_relaxed) > 0;
		const bool recordedOn = version_ != 0 && version != version_ && now == 0 && (holds || held_);
		version_ = version;
		held_ = holds;
		if (now != asked_ || recordedOn) {
			asked_ = now;
			target_ = indexOf(now);
		}
	}

	void restoreLive(ReelsLink& link) {
		if (link.orders.full() || !board_.liveDelivery.load(std::memory_order_relaxed))
			return;
		LoopSlot* s = board_.liveDelivery.exchange(nullptr, std::memory_order_acquire);
		if (!s)
			return;
		ReelsOrder o{ReelsOrder::RESTORE, s};
		o.replaces = board_.liveId.load(std::memory_order_relaxed);
		board_.liveId.store(s->id, std::memory_order_release);   // before the looper has it
		order(link, o);
		restoring_ = true;
	}

	void keepSaving(ReelsLink& link) {
		const int result = board_.saveResult.exchange(SlotBoard::SAVE_NONE, std::memory_order_acquire);
		if (result == SlotBoard::SAVE_OVER)
			saving_ = IDLE;
		else if (result == SlotBoard::SAVE_AGAIN)
			saving_ = ASKED;
		if (saving_ == ASKED && !link.recording.load(std::memory_order_relaxed)) {
			if (const uint32_t frames = link.takeFrames.load(std::memory_order_relaxed)) {
				board_.takeWanted.store(frames, std::memory_order_release);
				saving_ = WAITING_FOR_ROOM;
			}
			else
				saving_ = IDLE;   // cleared meanwhile
		}
		if (saving_ == WAITING_FOR_ROOM && !link.orders.full())
			if (LoopTake* t = board_.emptyTake.exchange(nullptr, std::memory_order_acquire)) {
				copiedFrom_ = session_;
				order(link, {ReelsOrder::COPY, nullptr, t});
				saving_ = COPYING;
			}
	}

	SlotBoard& board_;
	std::array<LoopSlot*, kReelsSlots> loaded_{};
	int target_ = -1;          // what's to play, -1 for TAKE
	uint32_t asked_ = 0;       // the id of what the looper was last asked for, or went to
	uint32_t number_ = 0;      // the last order's
	uint32_t session_ = 0, version_ = 0, refusals_ = 0;
	bool held_ = false;        // the looper had a recording, at version_
	Saving saving_ = IDLE;
	uint32_t copiedFrom_ = 0;  // the session the last copy was made in
	int adopting_ = -1;
	bool restoring_ = false;   // the last order but for later ones brought TAKE back
};

} // namespace loooop
