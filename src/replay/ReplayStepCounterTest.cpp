// SPDX-License-Identifier: GPL-3.0-or-later
//
// Regression harness for the replay inter-order step counter. ReplayWriter
// used to hold stepsSinceLastOrder in a Uint16 and move it over the wire with
// writeUint16, so after 65535 order-less ticks (~44 minutes at 25 Hz — routine
// in sparse AI runs and the 90000-tick trainer games) the counter silently
// wrapped, corrupting the tick-to-order alignment on read-back. Post-fix the
// counter is Uint32 on both sides. (Replays from before that fix are below
// REPLAY_MINIMUM_VERSION_MINOR and no longer load at all.)
//
// Covered here:
//   1. writer/reader round-trip with >65535 quiet steps between orders — the
//      read-back step delta is exact (would have wrapped to delta % 65536)
//   2. version floor/ceiling: replays older than REPLAY_MINIMUM_VERSION_MINOR
//      or newer than the running build are rejected
//   3. the replay header version, not VERSION_MINOR, is what orders are
//      decoded against
//
// The Order hierarchy is stubbed (same trick as
// NetSendOrderDecodeTest.cpp) so only ReplayWriter/ReplayReader plus
// OrderMessages.cpp are under test; libgag_server.a provides BinaryStream and
// the stream backends.

#include "Glob2Test.h"
#include <algorithm>
#include "unit/stubs/OrderStubs.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <string>
#include <SDL3/SDL.h>
#include "BinaryStream.h"
#include "StreamBackend.h"
#include "Order.h"
#include "OrderMessages.h"
#include "ReplayWriter.h"
#include "ReplayReader.h"
#include "Version.h"
#include "FileFormatVersions.h"

using namespace GAGCore;


namespace {

void check(bool ok, const char* what)
{
	CHECK_MESSAGE(ok, (what));
}

// Number of order-less steps between init and the first order in the
// round-trip test. Must exceed 65535 so a Uint16 counter would wrap
// (70000 % 65536 == 4464).
const Uint32 QUIET_STEPS = 70000;

// Write one NetSendOrder envelope, exactly like ReplayWriter's writeOrder.
void writeOrderEnvelope(OutputStream* stream, std::shared_ptr<Order> order)
{
	NetSendOrder msg(order);
	msg.encodeData(stream);
}

// 1. Writer/reader round-trip with a quiet stretch a Uint16 cannot hold.
void testWideRoundTrip()
{
	// The writer buffers to a file when given a path; a leading '/' bypasses
	// FileManager (which is not initialised in this harness).
	std::string path = (glob2test::profileDir() / "replay-stepcounter-test.replay").string();

	{
		ReplayWriter writer;
		writer.init(path, nullptr, [](GAGCore::OutputStream *) {});
		check(writer.isValid(), "roundTrip: writer initialised on file backend");

		for (Uint32 i = 0; i < QUIET_STEPS; i++)
			writer.advanceStep();
		writer.pushOrder(std::shared_ptr<Order>(new StepTestOrder()));
        unsigned observed=0;
        writer.setSaveObserver([&](const std::string &saved) {
            CHECK(saved==path);
            // Measure through a new handle: Windows stat() reads the directory entry,
            // whose size NTFS leaves at 0 while the writer still holds the file open.
            std::ifstream written(saved, std::ios::binary | std::ios::ate);
            CHECK(written.tellg() > 0);
            ++observed;
            throw std::runtime_error("optional metadata cannot stop recording");
        });
		writer.finish();
        CHECK(observed==1);
        writer.finish();
        CHECK(observed==1);
        writer.setSaveObserver({});
		// finish is idempotent, including destruction after an explicit finish.
	}

	FILE* fp = std::fopen(path.c_str(), "r");
	check(fp != NULL, "roundTrip: replay file written");
	if (fp == NULL)
		return;

	ReplayReader reader;
	bool loaded = reader.loadReplay(new BinaryInputStream(new FileStreamBackend(fp)), false);
	check(loaded, "roundTrip: replay loads (version accepted)");
	if (!loaded)
		return;

	// Under the old Uint16 counter this would read back as 70000 % 65536 = 4464.
	check(reader.getNumStepsTotal() == QUIET_STEPS, "roundTrip: step total survives >65535 quiet steps");

	// Step through: no order may fire at the Uint16-wrapped position...
	for (Uint32 i = 0; i < QUIET_STEPS % 65536; i++)
		reader.advanceStep();
	check(!reader.hasMoreOrdersThisStep(), "roundTrip: no order at the Uint16-wrapped step");

	// ...and the order must fire exactly at the true position.
	for (Uint32 i = QUIET_STEPS % 65536; i < QUIET_STEPS; i++)
		reader.advanceStep();
	check(reader.hasMoreOrdersThisStep(), "roundTrip: order due exactly at the true step");

	std::shared_ptr<Order> order = reader.retrieveOrder();
	check(order && order->getOrderType() == ORDER_DELETE, "roundTrip: order read back");

	check(reader.hasMoreOrdersThisStep(), "roundTrip: terminator due immediately after last order");
	std::shared_ptr<Order> terminator = reader.retrieveOrder();
	check(terminator && terminator->getOrderType() == ORDER_NULL, "roundTrip: NullOrder terminator");
	check(reader.isFinished(), "roundTrip: reader finished");

	std::remove(path.c_str());
}

// Hand-write a replay body (no game header) at the given version, with the
// Uint32 step counters. Returns an input stream over a
// copy of the written bytes (BinaryOutputStream deletes its backend on
// destruction, so the copy is taken while it is still alive); the caller
// passes ownership to ReplayReader::loadReplay.
BinaryInputStream* writeReplayBody(Uint16 versionMinor, Uint32 firstCounter, Uint32 finalCounter = 0, Uint32 checksum = 0, bool present = false)
{
	MemoryStreamBackend* writeBackend = new MemoryStreamBackend;
	MemoryStreamBackend* readBackend = nullptr;
	{
		BinaryOutputStream ostream(writeBackend);
		ostream.writeUint16(VERSION_MAJOR, "versionMajor");
		ostream.writeUint16(versionMinor, "versionMinor");
		ostream.writeUint32(firstCounter, "replayStepsSinceLastOrder");
		auto order = std::make_shared<StepTestOrder>();
		order->gameCheckSum = checksum;
        order->hasGameCheckSum=present || checksum!=0;
		writeOrderEnvelope(&ostream, order);
		ostream.writeUint32(finalCounter, "replayStepsSinceLastOrder");
		writeOrderEnvelope(&ostream, std::shared_ptr<Order>(new NullOrder()));
		if (versionMinor >= FILE_FORMAT_VERSION_CUSTOM_AI)
			ReplayTelemetry::Stream().write(&ostream);
		readBackend = new MemoryStreamBackend(*writeBackend);
	}
	// ostream's destructor freed writeBackend; readBackend owns its own copy.
	readBackend->seekFromStart(0);
	return new BinaryInputStream(readBackend);
}

// 2. Version floor and ceiling.
void testVersionBounds()
{
	for (Uint16 version : {194, 205, 209}) {
		ReplayReader beforeTargetFix;
		check(!beforeTargetFix.loadReplay(writeReplayBody(version, 1), false),
		      "material target boundary: earlier worker execution rejected");
	}
    ReplayReader previousStaffing;
    check(!previousStaffing.loadReplay(writeReplayBody(193,1),false),
          "replenishment boundary: immediate-dismissal replay rejected");
	{
		ReplayReader previous;
		check(!previous.loadReplay(writeReplayBody(165,1),false),
		      "population boundary: format165 slot-order replay rejected");
		ReplayReader population;
		check(!population.loadReplay(writeReplayBody(166,1),false),
		      "observation boundary: format166 replay uses older timing");
        for(Uint16 version:{167,168,169,170}) {
            ReplayReader oldRouting;
            check(!oldRouting.loadReplay(writeReplayBody(version,1),false),
                "air routing boundary: older simulation replay rejected");
        }
		ReplayReader current;
		check(current.loadReplay(writeReplayBody(REPLAY_MINIMUM_VERSION_MINOR,1),false),
		      "current delayed-publication replay accepted");
		ReplayReader previousModel;
		check(!previousModel.loadReplay(writeReplayBody(179,1),false),
		      "Adaptive16 boundary: earlier model replay rejected");
		ReplayReader observation;
		check(!observation.loadReplay(writeReplayBody(168,1),false),
		      "delayed publication boundary: format168 replay rejected");
	}
	for (Uint16 version : {137, 138, 139, 140, 141}) {
		ReplayReader reader;
		check(!reader.loadReplay(writeReplayBody(version, 1), false),
		      "versionBounds: replays from before hazard routing are rejected");
	}
	{
		ReplayReader reader;
		check(!reader.loadReplay(writeReplayBody(REPLAY_MINIMUM_VERSION_MINOR - 1, 1), false),
		      "versionBounds: replay older than the supported floor is rejected");
	}
	{
		ReplayReader reader;
		check(!reader.loadReplay(writeReplayBody(VERSION_MINOR + 1, 1), false),
		      "versionBounds: replay newer than this build is rejected");
	}
	{
		ReplayReader reader;
		check(reader.loadReplay(writeReplayBody(VERSION_MINOR, 1), false),
		      "versionBounds: current-version replay accepted");
	}
}

// 3. Both the initial scan and playback use the replay header version.
void testDecodeVersionPlumbing()
{
	// The oldest version the reader accepts. When the floor equals the current
	// build (as right after a floor bump) this still checks that the header
	// value is what reaches the decoder.
	const Uint16 oldVersion = REPLAY_MINIMUM_VERSION_MINOR;

	ReplayReader reader;
	lastDecodeVersionMinor = 0;
	bool loaded = reader.loadReplay(writeReplayBody(oldVersion, 7), false);
	check(loaded, "decodeVersion: oldest supported replay loads");
	if (!loaded)
		return;

	check(lastDecodeVersionMinor == oldVersion,
	      "decodeVersion: initial scan uses the replay header version");

	// Reset the recorder to check playback independently of the initial scan.
	lastDecodeVersionMinor = 0;

	for (Uint32 i = 0; i < 7; i++)
		reader.advanceStep();
	std::shared_ptr<Order> order = reader.retrieveOrder();
	check(order && order->getOrderType() == ORDER_DELETE, "decodeVersion: order read back");
	check(lastDecodeVersionMinor == oldVersion,
	      "decodeVersion: order decoded against the replay's version, not VERSION_MINOR");
}

}  // namespace

TEST_SUITE("ReplayStepCounter")
{
    TEST_CASE("truncated replay bodies never become zero-filled orders") {
        std::unique_ptr<BinaryInputStream> original(writeReplayBody(VERSION_MINOR, 7));
        original->seekFromEnd(0);
        const size_t length = original->getPosition();
        original->seekFromStart(0);
        std::string bytes(length, '\0');
        original->read(bytes.data(), length, "body");
        for (size_t cut = 0; cut < length; ++cut) {
            INFO(cut);
            auto* memory = new MemoryStreamBackend(bytes.data(), cut);
            memory->seekFromStart(0);
            ReplayReader reader;
            CHECK_FALSE(reader.loadReplay(new BinaryInputStream(memory), false));
            CHECK_FALSE(reader.isValid());
        }
    }

    TEST_CASE("replay playback rejects trailing data after the footer") {
        std::unique_ptr<BinaryInputStream> original(writeReplayBody(VERSION_MINOR, 7));
        original->seekFromEnd(0);
        const size_t length = original->getPosition();
        original->seekFromStart(0);
        std::string bytes(length, '\0');
        original->read(bytes.data(), length, "body");
        bytes.push_back(' ');
        ReplayReader reader;
        CHECK_FALSE(reader.loadReplay(
            new BinaryInputStream(new MemoryStreamBackend(std::move(bytes))), false));
        CHECK_FALSE(reader.isValid());
    }

	TEST_CASE("step totals cannot wrap") {
        ReplayReader reader;
        CHECK_FALSE(reader.loadReplay(writeReplayBody(VERSION_MINOR, 0xffffffffu, 1), false));
    }
    TEST_CASE("an order that cannot be frozen stops recording instead of throwing") {
        // The stubbed Order::getOrder decodes only ORDER_DELETE and ORDER_NULL,
        // so this order fails to freeze, as an over-long chat message once did.
        // That used to throw out of the live match that issued it.
        struct UndecodableOrder : public MiscOrder {
            Uint8 data[1]={0};
            Uint8 *getData(void) { return data; }
            bool setData(const Uint8*, int, Uint32) { return true; }
            int getDataLength(void) { return 1; }
            Uint8 getOrderType(void) { return ORDER_TEXT_MESSAGE; }
        };
        const auto path=(glob2test::profileDir()/"abandoned-deferred.replay").string();
        ReplayWriter writer; writer.init(path, nullptr, [](GAGCore::OutputStream *) {}); writer.enableDeferredChecksums([]{});
        writer.pushOrder(std::make_shared<StepTestOrder>());
        REQUIRE(writer.isValid());
        CHECK_NOTHROW(writer.pushOrder(std::make_shared<UndecodableOrder>()));
        CHECK_FALSE(writer.isValid());
        CHECK(writer.getOrderCount()==1);
        // Later orders, finishing and saving are quiet no-ops on the stopped recording.
        CHECK_NOTHROW(writer.pushOrder(std::make_shared<StepTestOrder>()));
        CHECK(writer.getOrderCount()==1);
        bool saved=false;
        writer.setSaveObserver([&](const std::string &) { saved=true; });
        CHECK_NOTHROW(writer.finish());
        CHECK_FALSE(saved);
        CHECK_FALSE(writer.write((glob2test::profileDir()/"abandoned-copy.replay").string()));
    }
    TEST_CASE("paused turns retain the first snapshot for their shared simulation tick") {
        const auto path=(glob2test::profileDir()/"paused-deferred.replay").string();
        ReplayWriter writer; writer.init(path, nullptr, [](GAGCore::OutputStream *) {}); writer.enableDeferredChecksums([]{});
        writer.pushOrder(std::make_shared<StepTestOrder>());
        writer.publishChecksum({0,111});
        writer.publishChecksum({0,222}); // A later paused network turn changed its world.
        writer.pushOrder(std::make_shared<StepTestOrder>()); writer.finish();
        ReplayReader reader;
        REQUIRE(reader.loadReplay(new BinaryInputStream(new FileStreamBackend(std::fopen(path.c_str(),"rb"))),false));
        reader.enableDeferredChecksums(); reader.publishChecksum({0,111});
        for (int i=0;i<2;++i) {
            auto order=reader.retrieveOrder(); CHECK(order->getOrderType()!=ORDER_NULL);
            CHECK(order->hasGameCheckSum); CHECK(order->gameCheckSum==111);
        }
        CHECK(reader.retrieveOrder()->getOrderType()==ORDER_NULL);
        CHECK_NOTHROW(reader.finishChecksumValidation()); CHECK(reader.isValid());
    }
    TEST_CASE("delayed replay checks validate their original source tick") {
        ReplayReader reader;
        REQUIRE(reader.loadReplay(writeReplayBody(VERSION_MINOR,0,0,123),false));
        reader.enableDeferredChecksums();
        CHECK(reader.retrieveOrder()->getOrderType()!=ORDER_NULL);
        reader.publishChecksum({0,123});
        CHECK_NOTHROW(reader.finishChecksumValidation());
    }
    TEST_CASE("delayed replay mismatch and missing terminal work fail validation") {
        ReplayReader reader;
        REQUIRE(reader.loadReplay(writeReplayBody(VERSION_MINOR,0,0,123),false));
        reader.enableDeferredChecksums(); reader.retrieveOrder();
        CHECK_THROWS_AS(reader.publishChecksum({0,456}),std::ios_base::failure);
        CHECK_FALSE(reader.isValid());
        REQUIRE(reader.loadReplay(writeReplayBody(VERSION_MINOR,0,0,123),false));
        reader.enableDeferredChecksums(); reader.retrieveOrder();
        CHECK_THROWS_AS(reader.finishChecksumValidation(),std::ios_base::failure);
    }
    TEST_CASE("zero is a valid delayed checksum when explicitly present") {
        ReplayReader reader;
        REQUIRE(reader.loadReplay(writeReplayBody(VERSION_MINOR,0,0,0,true),false));
        reader.enableDeferredChecksums(); reader.retrieveOrder();
        CHECK_THROWS_AS(reader.publishChecksum({0,1}),std::ios_base::failure);
    }
    TEST_CASE("checksum mismatch closes playback safely") {
        ReplayReader reader;
        REQUIRE(reader.loadReplay(writeReplayBody(VERSION_MINOR, 0, 0, 123), false));
        reader.setCheckSum(456);
        CHECK(reader.retrieveOrder()->getOrderType() == ORDER_NULL);
        CHECK_FALSE(reader.isValid());
    }
    TEST_CASE("legacy create decoder respects both historical payload lengths") {
        const Uint8 shortPayload[20] = {};
        auto shortOrder = OrderCreate::deserialize(shortPayload, sizeof(shortPayload), FILE_FORMAT_VERSION_ORDER_CREATE_FLAG_RADIUS - 1);
        REQUIRE(shortOrder);
        CHECK(shortOrder->unitWorkingFuture == shortOrder->unitWorking);
        Uint8 oldPayload[24] = {}; oldPayload[23] = 7;
        auto oldOrder = OrderCreate::deserialize(oldPayload, sizeof(oldPayload), FILE_FORMAT_VERSION_ORDER_CREATE_FLAG_RADIUS - 1);
        REQUIRE(oldOrder);
        CHECK(oldOrder->unitWorkingFuture == 7);
        CHECK_FALSE(OrderCreate::deserialize(shortPayload, sizeof(shortPayload), VERSION_MINOR));
    }

	TEST_CASE("WideRoundTrip") { testWideRoundTrip(); }
	TEST_CASE("VersionBounds") { testVersionBounds(); }
	TEST_CASE("DecodeVersionPlumbing") { testDecodeVersionPlumbing(); }
}
