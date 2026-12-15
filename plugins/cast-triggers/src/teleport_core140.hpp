#pragma once

#include "wide_event_provider.hpp"

namespace ruffneckk::cast_triggers::teleport {

// 1.4 moves the client handler for the 0x9A position-proc packet into Core.
// Guard its routing, fixed packet length, receiver, and native helper bindings.
inline constexpr std::string_view ImageServerDispatch140 =
    "5556574883ec30488d6c243048c745f8feffffff4885c90f84eb0000008b058508faff8b154b8bfaff654c8b04255800"
    "0000498b14d03b82b41300000f8fce000000440fb6094981f9ae0000000f87b50000004b8d14894c8d05f2ecf9ff498b"
    "44d0084885c00f849c000000450fb6c94183f9727e1b4183f973742e4183f97874344181f9a600000075400fb75102eb"
    "4b4183f91674284183f970752e0fb651018d14d506000000eb320fb651146bd24383c215eb260fb6510683c207eb1d0f"
    "b651038d14d283c204eb11498d14d0448b421031d24585c0410f4fd0448b05918afaff654c8b0c25580000004b8b3cc1"
    "8bb7dc1e00008997dc1e0000ffd090488d87dc1e000089304883c4305f5e5dc3488d059107faff4889ce4889c1e8aa8b"
    "c5ff4889f1833d7c07faffff0f8510ffffffe899a4a4ff488d0d6a07faffe8418cc5ff4889f1e9f7feffff";
inline constexpr std::string_view PositionProcReceiver140 =
    "5541574156415541545657534881ecc8010000488dac248000000048c78540010000feffffff0fb6510183fa060f8398"
    "0000000fb7410689853c0100000fb6790a0fb7590b440fb7690d66448b790f66448b6111668b71138b4902ff15078247"
    "00904989c64885c00f84e90000004c89f1ff15817e47009083f8017726488b054c7f4700c744242800000000c7442420"
    "000000004c89f14489fa4589e04531c9ffd090488b0566b54700668974242844896c24204c89f18b953c0100004189f8"
    "4189d9ffd090e98c0000000fb6318b0530bc570065488b0c2558000000488b04c1c680d91e000001488d0d1013570031"
    "d2e8caa8dbff84c0755d488d7dbc41b8800100004889f931d2e8c22d2500488d05fb65350048894424204c8d055f6635"
    "00ba800100004889f94189f1e87f5adcff488d0dc7125700b2014531c0e83e67ddff84c07511488d0d33033200488d55"
    "bce85ac7bcff904881c4c80100005b5f5e415c415d415e415f5dc3";
inline constexpr std::string_view ImageServerTableInit140 =
    "55565753b8881b0000e8922923004829c4488dac248000000048c785001b0000feffffff31f6488d8d1010000041b878"
    "05000031d2e836572300488d8d8815000041b87805000031d2e822572300488d3de377330066662e0f1f840000000000"
    "488b05b9b84800480307488984f51010000089f1ff153eaf450090488984f58815000048ffc64883c7204881feaf0000"
    "0075cd488b1586b74500488d4da841b868100000e8a7562300b828000000488d0db3773300488d1554d5fdffeb0a6690"
    "4883c0304883c140488379e00074054889540590483d78100000740d4883390074de48895405a8ebd7488d3590465500"
    "31ff41b8581b00004889f131d2e86e5623000f57c066662e0f1f840000000000c604370048c744370800000000c74437"
    "10ffffffff0f11443718c64437280048c744373000000000c7443738ffffffff0f29443740c64437500048c744375800"
    "000000c7443760ffffffff0f114437684881ffe01a00007430c64437780048c784378000000000000000c78437880000"
    "00ffffffff0f298437900000004881c7a0000000e977ffffff488d0500465500488d4db831d24531c00f1f8000000000"
    "4c8b49f04e398cc510100000410f94c241b3024528d34d85c9450fb6d3440f44d2448b59f8488b394a8b9cc588150000"
    "448850e04c8948e8448958f0488978f848891849ffc04883c0284883c1184981f8af00000075a9b808000000488d0d0d"
    "cb3300eb1766662e0f1f8400000000004883c010483db8070000743b488b1408440fb64408f84981f8af000000410f93"
    "c14885d2410f94c24508ca75d34f8d04804a837cc6080074c74e8d04c641c6000249895008ebb9b830000000488d0de5"
    "753300488d15d6020000eb0c0f1f40004883c0504883c140488179e0208d0700751248837c30d800740ac64430d00248"
    "895430d8483d601b0000741b488139208d070075cb48833c300074c4c64430f80248891430ebb94881c4881b00005b5f"
    "5e5dc3";

template <typename T>
T ReadReceiverWitness(const std::uint8_t* at) noexcept {
    T value{};
    std::memcpy(&value, at, sizeof value);
    return value;
}

inline bool ValidateClientReceiver140(const std::uint8_t* base, const std::uint8_t* core,
        const void* dispatchExport) noexcept {
    constexpr auto PacketRow = 0x22BCAB0;
    constexpr auto Thunk = 0x3E2C7EA;
    constexpr auto ThunkSlot = 0x3E2B710;
    constexpr auto Dispatch = 0xA16930;
    constexpr auto Receiver = 0x4437A0;
    constexpr auto Init = 0x460F00;
    constexpr auto ActiveRow = 0x9B5680 + 0x9A * 0x28;
    constexpr auto InitGuard = 0x9B71D8;
    constexpr auto Override = 0x79DE90;
    constexpr std::uint32_t Length = 0x15;
    if (dispatchExport != core + Dispatch
            || ReadReceiverWitness<const void*>(base + PacketRow) != base + Thunk
            || ReadReceiverWitness<std::uint32_t>(base + PacketRow + 8) != Length
            || !wide_events::Matches(base + Thunk, "ff2520efffff")
            || ReadReceiverWitness<const void*>(base + ThunkSlot) != dispatchExport
            || !wide_events::Matches(core + Dispatch, ImageServerDispatch140)
            || !wide_events::Matches(core + Receiver, PositionProcReceiver140)
            || !wide_events::Matches(core + Init, ImageServerTableInit140)
            || ReadReceiverWitness<std::uint64_t>(core + Override) != 0x9A
            || ReadReceiverWitness<const void*>(core + Override + 8) != core + Receiver
            || ReadReceiverWitness<std::uint32_t>(core + 0x799A78) != 0x12BD00
            || ReadReceiverWitness<std::uint32_t>(core + 0x799A80) != Length) return false;

    // The C++ static guard is zero before lazy initialization. Once the
    // table exists, the live handler and length must match the guarded setup.
    const auto guard = ReadReceiverWitness<std::int32_t>(core + InitGuard);
    const auto handler = ReadReceiverWitness<const void*>(core + ActiveRow + 8);
    const auto length = ReadReceiverWitness<std::uint32_t>(core + ActiveRow + 16);
    if (guard == 0 ? (handler != nullptr || length != 0)
                   : (guard == -1 || handler != core + Receiver || length != Length)) return false;

    struct Binding { std::uintptr_t descriptor; std::uintptr_t target; };
    constexpr Binding bindings[]{
        {0x8BBA08, 0x9A5D0}, {0x8BB698, 0x34B9D0},
        {0x8BB770, 0xFB730}, {0x8BEDB0, 0x231030},
    };
    for (const auto& binding : bindings) {
        if (ReadReceiverWitness<std::uintptr_t>(core + binding.descriptor + 8) != binding.target
                || ReadReceiverWitness<const void*>(core + binding.descriptor) != base + binding.target) return false;
    }
    return true;
}

} // namespace ruffneckk::cast_triggers::teleport
