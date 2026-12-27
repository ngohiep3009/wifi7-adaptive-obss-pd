// Experimental variant of the supplied review2 implementation. Use --baseline4=1.
// Changes: proactive NACK trigger, conditional hold across changes, and
// delay credit near full delivery and threshold release when load shifts.
// This is a research candidate. It keeps the original measurement conventions.
#include <fstream>
#include <array>
#include <algorithm>
#include <string>
#include <cmath>
#include <vector>
#include "ns3/core-module.h"
#include "ns3/network-module.h"
#include "ns3/internet-module.h"
#include "ns3/wifi-module.h"
#include "ns3/mobility-module.h"
#include "ns3/applications-module.h"
#include "ns3/flow-monitor-module.h"
#include <iostream>

using namespace ns3;
// =====================================================
// M2: MAC EVENT COUNTERS
// =====================================================

struct MacEventStats
{
    uint64_t acked = 0;
    uint64_t nacked = 0;
    uint64_t dropped = 0;
    uint64_t responseTimeout = 0;
};

MacEventStats macEventStats[2];

// B4-R: OBSS/PD "Reset" events (an inter-BSS frame was ignored) per BSS, and
// the evaluation token / round-robin turn shared by the two controllers.
uint64_t g_obssResetCount[2] = {0, 0};
int g_b4Token = -1;
static bool g_fastBaseline = false;
static bool g_yieldBaseline = false;
static int g_shiftOld = -1;
static unsigned g_yieldCount = 0;

// Shift-R2 experiment: require consecutive fresh samples from the same BSS.
static bool
FastBaselineReady(bool enabled, bool fresh, bool valid, double queue, double delivery,
                  double nack, uint64_t samples, uint32_t minSamples, double minNack,
                  uint32_t& streak)
{
    if (!enabled || !fresh || !valid || samples < minSamples ||
        !(queue >= 0.85 && delivery <= 0.90 && nack >= minNack))
    {
        streak = 0;
        return false;
    }
    if (streak < 2)
    {
        ++streak;
    }
    return streak == 2;
}
int g_b4NextTurn = 0;
int g_b4HarmRung = 99;            // lowest rung found harmful in this load regime
uint32_t g_b4HarmExpire = 0;     // window index at which that memory expires
uint64_t g_b4LevelSeq = 0;       // increments on every OBSS/PD level change (either BSS)
uint32_t g_b4LastChangeWindow = 0;

void
ObssResetCounterCallback(uint32_t bssIdx,
                         uint8_t bssColor,
                         dBm_u rssiDbm,
                         bool powerRestricted,
                         dBm_u txPowerMaxDbmSiso,
                         dBm_u txPowerMaxDbmMimo)
{
    (void)bssColor;
    (void)rssiDbm;
    (void)powerRestricted;
    (void)txPowerMaxDbmSiso;
    (void)txPowerMaxDbmMimo;
    g_obssResetCount[bssIdx]++;
}

constexpr double QOS_WINDOW_DURATION = 0.2;

void
ResetMacEventCounters()
{
    macEventStats[0] = MacEventStats{};
    macEventStats[1] = MacEventStats{};
}

void
AckedMpduCallback(uint32_t bssIndex, Ptr<const WifiMpdu> mpdu)
{
    macEventStats[bssIndex].acked++;
}

void
NAckedMpduCallback(uint32_t bssIndex, Ptr<const WifiMpdu> mpdu)
{
    macEventStats[bssIndex].nacked++;
}

void
DroppedMpduCallback(uint32_t bssIndex,
                    WifiMacDropReason reason,
                    Ptr<const WifiMpdu> mpdu)
{
    macEventStats[bssIndex].dropped++;
}

void
MpduResponseTimeoutCallback(uint32_t bssIndex,
                            uint8_t reason,
                            Ptr<const WifiMpdu> mpdu,
                            const WifiTxVector& txVector)
{
    macEventStats[bssIndex].responseTimeout++;
}

void
ConnectMacEventTraces(Ptr<WifiMac> mac, uint32_t bssIndex)
{
    NS_ABORT_MSG_IF(!mac, "Cannot get AP WifiMac");

    bool ackConnected = mac->TraceConnectWithoutContext(
        "AckedMpdu",
        MakeBoundCallback(&AckedMpduCallback, bssIndex));

    bool nackConnected = mac->TraceConnectWithoutContext(
        "NAckedMpdu",
        MakeBoundCallback(&NAckedMpduCallback, bssIndex));

    bool dropConnected = mac->TraceConnectWithoutContext(
        "DroppedMpdu",
        MakeBoundCallback(&DroppedMpduCallback, bssIndex));

    bool timeoutConnected = mac->TraceConnectWithoutContext(
        "MpduResponseTimeout",
        MakeBoundCallback(&MpduResponseTimeoutCallback, bssIndex));

    NS_ABORT_MSG_IF(
        !ackConnected || !nackConnected ||
        !dropConnected || !timeoutConnected,
        "Failed to connect one or more MAC event traces");
}
// =====================================================
// OBSS/PD RESET EVENT COUNTERS
// =====================================================

uint64_t obssResetBss1 = 0;
uint64_t obssResetBss2 = 0;

void
ObssPdResetCallback(uint8_t bssColor,
                    dBm_u rssiDbm,
                    bool powerRestricted,
                    dBm_u txPowerMaxDbmSiso,
                    dBm_u txPowerMaxDbmMimo)
{
    if (bssColor == 1)
    {
        obssResetBss1++;
    }
    else if (bssColor == 2)
    {
        obssResetBss2++;
    }
}

// =====================================================
// RUNTIME OBSS/PD CONTROL
// =====================================================

Ptr<ObssPdAlgorithm>
GetObssPdAlgorithm(Ptr<NetDevice> netDevice)
{
    Ptr<WifiNetDevice> device =
        DynamicCast<WifiNetDevice>(netDevice);

    NS_ABORT_MSG_IF(!device, "Wi-Fi device not found");

    auto hePhy =
        std::dynamic_pointer_cast<HePhy>(
            device->GetPhy()->GetPhyEntity(WIFI_MOD_CLASS_HE));

    NS_ABORT_MSG_IF(!hePhy, "HE PHY not found");

    Ptr<ObssPdAlgorithm> algorithm =
        hePhy->GetObssPdAlgorithm();

    NS_ABORT_MSG_IF(!algorithm, "OBSS/PD algorithm not found");

    return algorithm;
}

void
ChangeObssPdLevel(Ptr<ObssPdAlgorithm> algorithm,
                  double newLevel,
                  uint32_t apId)
{
    NS_ABORT_MSG_IF(newLevel < -82.0 || newLevel > -62.0,
                    "OBSS/PD level outside test range");

    DoubleValue oldValue;
    algorithm->GetAttribute("ObssPdLevel", oldValue);

    algorithm->SetAttribute(
        "ObssPdLevel", DoubleValue(newLevel));

    DoubleValue currentValue;
    algorithm->GetAttribute("ObssPdLevel", currentValue);

    std::cout
        << "[OBSS UPDATE] Time: "
        << Simulator::Now().GetSeconds()
        << " s | AP" << apId
        << " | Old: " << oldValue.Get()
        << " dBm | New: " << currentValue.Get()
        << " dBm"
        << std::endl;
}

void
SetObssPdLevelForDevices(NetDeviceContainer devices, double obssPdLevel)
{
    for (uint32_t i = 0; i < devices.GetN(); ++i)
    {
        Ptr<ObssPdAlgorithm> algorithm =
            GetObssPdAlgorithm(devices.Get(i));

        algorithm->SetAttribute(
            "ObssPdLevel", DoubleValue(obssPdLevel));
    }
}
// =====================================================
// PER-DEVICE OBSS/PD MONITORING
// =====================================================

struct ObssDeviceStats
{
    uint64_t resets = 0;
    uint64_t restricted = 0;
    double lastSiso = 0;
    double lastMimo = 0;
};

ObssDeviceStats deviceStats[8];

void
DeviceResetCallback(uint32_t deviceId,
                    uint8_t bssColor,
                    dBm_u rssiDbm,
                    bool powerRestricted,
                    dBm_u txPowerMaxDbmSiso,
                    dBm_u txPowerMaxDbmMimo)
{
    auto& stats = deviceStats[deviceId];

    stats.resets++;

    if (powerRestricted)
    {
        stats.restricted++;
        stats.lastSiso = txPowerMaxDbmSiso;
        stats.lastMimo = txPowerMaxDbmMimo;
    }
}

void
PrintObssStats(NetDeviceContainer devices)
{
    std::cout
        << "\n===== OBSS/PD SNAPSHOT AT "
        << Simulator::Now().GetSeconds()
        << " s =====\n";

    for (uint32_t i = 0; i < devices.GetN(); i++)
    {
        auto algorithm = GetObssPdAlgorithm(devices.Get(i));

        DoubleValue level;
        algorithm->GetAttribute("ObssPdLevel", level);

        auto& stats = deviceStats[i];

        std::cout
            << "Device " << i
            << " | Threshold: " << level.Get()
            << " dBm | Resets: " << stats.resets
            << " | Restricted: " << stats.restricted;

        if (stats.restricted > 0)
        {
            std::cout
                << " | Max SISO: " << stats.lastSiso
                << " dBm | Max MIMO: " << stats.lastMimo
                << " dBm";
        }

        std::cout << std::endl;

        stats = ObssDeviceStats{};
    }
}


// =====================================================
// PHY TRANSMISSION MONITORING
// =====================================================

std::ofstream phyTraceFile;

void
PhyTransmissionCallback(uint32_t apId,
                        Ptr<WifiNetDevice> device,
                        WifiConstPsduMap psduMap,
                        WifiTxVector txVector,
                        double txPowerW)
{
    if (!phyTraceFile.is_open() || txPowerW <= 0)
    {
        return;
    }

    bool hasData = false;

    for (const auto& entry : psduMap)
    {
        auto psdu = entry.second;

        for (std::size_t i = 0; i < psdu->GetNMpdus(); i++)
        {
            if (psdu->GetHeader(i).IsData())
            {
                hasData = true;
                break;
            }
        }

        if (hasData)
        {
            break;
        }
    }

    if (!hasData)
    {
        return;
    }

    auto modulationClass = txVector.GetModulationClass();

    std::string modulation = "OTHER";

    if (modulationClass == WIFI_MOD_CLASS_EHT)
    {
        modulation = "EHT";
    }
    else if (modulationClass == WIFI_MOD_CLASS_HE)
    {
        modulation = "HE";
    }

    auto mode = txVector.GetMode(psduMap.begin()->first);

    int mcs = -1;

    if (modulation == "HE" || modulation == "EHT")
    {
        mcs = static_cast<int>(mode.GetMcsValue());
    }

    DoubleValue threshold;

    GetObssPdAlgorithm(device)->GetAttribute(
        "ObssPdLevel", threshold);

    double txPowerWithGainDbm =
        10.0 * std::log10(txPowerW * 1000.0);

    double txGain = device->GetPhy()->GetTxGain();

    double txPowerDbm = txPowerWithGainDbm - txGain;

    phyTraceFile
        << Simulator::Now().GetSeconds() << ","
        << apId << ","
        << threshold.Get() << ","
        << modulation << ","
        << mode.GetUniqueName() << ","
        << mcs << ","
        << txVector.GetChannelWidth() << ","
        << static_cast<int>(txVector.GetNssMax()) << ","
        << txGain << ","
        << txPowerDbm << ","
        << txPowerWithGainDbm
        << "\n";
}


// =====================================================
// PER-SECOND QOS MONITORING
// =====================================================

std::ofstream qosWindowFile;
std::ofstream baseline3ControlFile;
std::ofstream baseline4ControlFile;

struct BssControllerState
{
    double currentObssPd = -82.0;
    double prevObssPd = -82.0;

    // Per-window bookkeeping
    uint64_t prevCumTx = 0;
    uint64_t prevResets = 0;
    double prevOffered = 0.0;
    bool hasPrevOffered = false;

    // B4-R2 evaluation state machine
    enum Phase : int
    {
        IDLE = 0,
        BASELINE = 1,
        STEP = 2,
        PROBE = 3
    };
    int phase = IDLE;
    uint32_t phaseCount = 0;
    uint32_t settleLeft = 0;
    uint32_t lowPressureCount = 0;
    uint32_t nackStreak = 0;
    uint32_t overloadStreak = 0;
    bool freshBaseline = false;

    double baseLevel = -82.0;
    double probeLevel = -82.0;

    // Baseline epoch statistics (pooled over both BSSs)
    uint32_t baseN = 0;
    double baseG = 0.0;
    double baseG2 = 0.0;
    double baseDelay = 0.0;
    double baseNackNum = 0.0;
    double baseNackDen = 0.0;
    uint64_t baseResets = 0;

    // Probe epoch statistics
    uint32_t probeN = 0;
    uint32_t probeWindowsSeen = 0;
    double probeG = 0.0;
    double probeG2 = 0.0;
    double probeDelay = 0.0;
    double probeNackNum = 0.0;
    double probeNackDen = 0.0;
    uint64_t probeResets = 0;

    // A finished epoch can serve as the next baseline if nothing changed since
    bool carryValid = false;
    uint64_t carrySeq = 0;
    uint32_t carryWindow = 0;
};

void
RecordQosWindow(ApplicationContainer serverApps,
                Ptr<FlowMonitor> monitor,
                Ptr<Ipv4FlowClassifier> classifier,
                std::array<uint64_t, 6> previousReceived,
                std::array<uint32_t, 6> previousFlowRx,
                std::array<int64_t, 6> previousDelayNs,
                double windowStart,
                double simDuration,
                bool baseline3,
                NetDeviceContainer adaptiveDevices,
                double currentObssPd,
                bool baseline4,
                NetDeviceContainer bss1AdaptiveDevices,
                NetDeviceContainer bss2AdaptiveDevices,
                std::array<BssControllerState, 2>* bssStates,
                double offeredLoad1Mbps,
                double offeredLoad2Mbps,
                Ptr<NetDevice> ap1NetDevice,
                Ptr<NetDevice> ap2NetDevice)
{
    std::array<uint64_t, 6> currentReceived{};
    std::array<uint32_t, 6> currentFlowRx{};
    std::array<int64_t, 6> currentDelayNs{};

    uint64_t bss1Received = 0, bss2Received = 0;
    uint64_t bss1DelayNs = 0, bss2DelayNs = 0;
    uint64_t bss1DelayPackets = 0, bss2DelayPackets = 0;
    uint64_t bss1CumTx = 0, bss2CumTx = 0;
    uint64_t bss1CumRx = 0, bss2CumRx = 0;

    for (uint32_t i = 0; i < 6; i++)
    {
        Ptr<UdpServer> server = DynamicCast<UdpServer>(serverApps.Get(i));
        NS_ABORT_MSG_IF(!server, "UDP server not found");

        currentReceived[i] = server->GetReceived();
        uint64_t delta = currentReceived[i] - previousReceived[i];

        if (i < 3) bss1Received += delta;
        else bss2Received += delta;
    }

    for (const auto& flow : monitor->GetFlowStats())
    {
        auto tuple = classifier->FindFlow(flow.first);

        if (tuple.protocol != 17 ||
            tuple.destinationPort < 9000 ||
            tuple.destinationPort > 9005)
            continue;

        uint32_t index = tuple.destinationPort - 9000;
        currentFlowRx[index] = flow.second.rxPackets;
        currentDelayNs[index] = flow.second.delaySum.GetNanoSeconds();

        uint32_t rxDelta = currentFlowRx[index] - previousFlowRx[index];
        int64_t delayDelta = currentDelayNs[index] - previousDelayNs[index];

        if (index < 3)
        {
            bss1DelayPackets += rxDelta;
            bss1DelayNs += delayDelta;
            bss1CumTx += flow.second.txPackets;
            bss1CumRx += flow.second.rxPackets;
        }
        else
        {
            bss2DelayPackets += rxDelta;
            bss2DelayNs += delayDelta;
            bss2CumTx += flow.second.txPackets;
            bss2CumRx += flow.second.rxPackets;
        }
    }

    constexpr double WINDOW_TIME_EPSILON = 1e-9;

    if (windowStart >= simDuration - WINDOW_TIME_EPSILON)
    {
        windowStart = simDuration;
    }

    double windowEnd = (windowStart < simDuration)
        ? std::min(windowStart + QOS_WINDOW_DURATION, simDuration)
        : simDuration + 1.0;

    double actualWindowDuration = windowEnd - windowStart;

    NS_ABORT_MSG_IF(actualWindowDuration <= 0.0,
                    "QoS window duration must be positive");

    double bss1Goodput =
        bss1Received * 1024.0 * 8.0 /
        actualWindowDuration / 1e6;

    double bss2Goodput =
        bss2Received * 1024.0 * 8.0 /
        actualWindowDuration / 1e6;

    double bss1MeanDelayMs = bss1DelayPackets ?
        static_cast<double>(bss1DelayNs) / bss1DelayPackets / 1e6 : 0.0;
    double bss2MeanDelayMs = bss2DelayPackets ?
        static_cast<double>(bss2DelayNs) / bss2DelayPackets / 1e6 : 0.0;

    // Sample AP AC_BE queues BEFORE B4 makes its control decision.
    Ptr<WifiNetDevice> ap1Wifi =
        DynamicCast<WifiNetDevice>(ap1NetDevice);
    Ptr<WifiNetDevice> ap2Wifi =
        DynamicCast<WifiNetDevice>(ap2NetDevice);

    NS_ABORT_MSG_IF(!ap1Wifi || !ap2Wifi,
                    "Cannot get AP WifiNetDevice");

    Ptr<WifiMacQueue> ap1Queue =
        ap1Wifi->GetMac()->GetTxopQueue(AC_BE);
    Ptr<WifiMacQueue> ap2Queue =
        ap2Wifi->GetMac()->GetTxopQueue(AC_BE);

    NS_ABORT_MSG_IF(!ap1Queue || !ap2Queue,
                    "Cannot get AP AC_BE MAC queue");

    std::array<uint32_t, 2> queuePackets = {
        ap1Queue->GetNPackets(), ap2Queue->GetNPackets()
    };
    std::array<uint32_t, 2> queueBytes = {
        ap1Queue->GetNBytes(), ap2Queue->GetNBytes()
    };
    std::array<uint32_t, 2> queueCapacity = {
        ap1Queue->GetMaxSize().GetValue(),
        ap2Queue->GetMaxSize().GetValue()
    };

    std::array<double, 2> queueOccupancy = {0.0, 0.0};
    for (uint32_t b = 0; b < 2; ++b)
    {
        if (queueCapacity[b] > 0)
        {
            queueOccupancy[b] =
                static_cast<double>(queuePackets[b]) / queueCapacity[b];
        }
    }

    // Baseline 3: delay-only adaptive OBSS/PD controller
    if (baseline3 && windowStart < simDuration)
    {
        const double targetDelayMs = 10.0;
        const double stepDb = 2.0;
        const double minObssPd = -82.0;
        const double maxObssPd = -62.0;

        uint64_t totalDelayPackets =
            bss1DelayPackets + bss2DelayPackets;

        double networkMeanDelayMs = -1.0;
        double newObssPd = currentObssPd;
        std::string action = "HOLD";

        if (totalDelayPackets > 0)
        {
            networkMeanDelayMs =
                static_cast<double>(bss1DelayNs + bss2DelayNs) /
                totalDelayPackets / 1e6;

            if (networkMeanDelayMs > targetDelayMs)
            {
                newObssPd = std::max(
                    minObssPd, currentObssPd - stepDb);
                action = (newObssPd != currentObssPd)
                    ? "DECREASE" : "HOLD";
            }
            else
            {
                newObssPd = std::min(
                    maxObssPd, currentObssPd + stepDb);
                action = (newObssPd != currentObssPd)
                    ? "INCREASE" : "HOLD";
            }

            if (newObssPd != currentObssPd)
            {
                SetObssPdLevelForDevices(adaptiveDevices, newObssPd);
            }
        }
        else
        {
            action = "NO_RX";
        }

        if (baseline3ControlFile.is_open())
        {
            baseline3ControlFile
                << windowStart << ","
                << windowEnd << ","
                << networkMeanDelayMs << ","
                << targetDelayMs << ","
                << currentObssPd << ","
                << newObssPd << ","
                << action << ","
                << totalDelayPackets << "\n";
        }

        std::cout << "[Baseline 3] Delay: "
                  << networkMeanDelayMs << " ms"
                  << " | OBSS/PD: " << currentObssPd
                  << " -> " << newObssPd << " dBm"
                  << " | Action: " << action << std::endl;

        currentObssPd = newObssPd;
    }

    // =========================================================================
    // B4-R2 (review controller, revision 2)
    //
    // Changes versus B4-R, all derived from the S2 35 m trace:
    //  1. Harm is watched from the FIRST window after a threshold step (no blind
    //     skip window) on the pooled goodput of BOTH BSSs.
    //  2. Harm memory is shared by both BSSs and scoped to the load regime: a
    //     rung that failed blocks itself and everything above until the regime
    //     changes or kHarmMemoryWindows pass. No exponential retry of a rung.
    //  3. Benefit is decided on pooled epochs of 10 windows with a standard-error
    //     test, so noise cannot be accepted as "improvement".
    //  4. A rung that ignores no OBSS frame is classified after 2 windows and the
    //     existing baseline is reused (no 8-window epoch to learn "nothing").
    //  5. Objective: G = sum(goodput)/sum(offered) (<=1). Delay is only a guard
    //     while queues are not saturated, NACK only a secondary harm signal.
    // =========================================================================
    (void)offeredLoad1Mbps;
    (void)offeredLoad2Mbps;

    if (baseline4 && windowStart < simDuration)
    {
        constexpr double kLadderStepDb = 4.0;
        constexpr double kMinObssPd = -82.0;
        // Experimental policy. No distance, clock or scenario input.
        constexpr double kWatchNack = 0.20;
        constexpr uint32_t kMinMacSamples = 64;
        constexpr uint32_t kNackWindows = 2;
        constexpr double kRetainTolerance = 0.02;
        constexpr double kDelayGainRatio = 0.15;
        constexpr double kDelayGainMs = 0.50;
        constexpr double kNearFullDelivery = 0.97;
        constexpr double kMaxGoodputCost = 0.005;
        constexpr int kTopRung = 5; // (-62 - -82) / 4

        // "Needs relief" triggers
        constexpr double kDrRelief = 0.97;
        constexpr double kDelayReliefMs = 20.0;
        constexpr double kQueueRelief = 0.50;

        // Load-change detection and epoch lengths (0.2 s windows)
        constexpr double kLoadChangeFrac = 0.15;
        constexpr uint32_t kSettleWindows = 2;
        constexpr uint32_t kBaselineWindows = 10;
        constexpr uint32_t kProbeWindows = 10;
        constexpr uint32_t kDecayWindows = 15;
        constexpr uint32_t kCarryMaxAgeWindows = 15;

        // Harm guards (fractions of the baseline pooled delivery ratio)
        constexpr double kHarmDropFirstWindow = 0.10;
        constexpr double kHarmDropSoft = 0.05;
        constexpr double kHarmNackJump = 0.15;
        constexpr double kHarmDropSingleCatastrophic = 0.20;
        constexpr double kHarmDropRunningMean = 0.05;

        // Benefit test
        constexpr double kMinGain = 0.015;
        constexpr double kSeMultiplier = 2.0;

        // Delay guard (only informative while queues are not saturated)
        constexpr double kDelayInformativeMs = 100.0;
        constexpr double kDelayGuardRatio = 2.0;
        constexpr double kDelayGuardAbsMs = 20.0;

        // Regime-scoped harm memory
        constexpr uint32_t kHarmMemoryWindows = 150; // 30 s

        const uint32_t currentWindowIdx =
            static_cast<uint32_t>(
                std::llround((windowStart - 1.0) / QOS_WINDOW_DURATION)) + 1;

        auto rungOf = [&](double level) {
            return static_cast<int>(std::llround((level - kMinObssPd) / kLadderStepDb));
        };
        auto levelOf = [&](int rung) {
            return kMinObssPd + kLadderStepDb * rung;
        };

        std::array<double, 2> goodput = {bss1Goodput, bss2Goodput};
        std::array<double, 2> delayMs = {bss1MeanDelayMs, bss2MeanDelayMs};
        std::array<uint64_t, 2> cumTx = {bss1CumTx, bss2CumTx};
        std::array<uint64_t, 2> rxPkts = {bss1DelayPackets, bss2DelayPackets};
        std::array<uint64_t, 2> txDelta = {0, 0};
        std::array<double, 2> offered = {0.0, 0.0};
        std::array<double, 2> dr = {1.0, 1.0};
        std::array<double, 2> nackRatio = {0.0, 0.0};
        std::array<uint64_t, 2> resetsWin = {0, 0};
        std::array<bool, 2> needRelief = {false, false};
        std::array<bool, 2> eligible = {false, false};
        bool regimeChange = false;
        std::array<bool, 2> falling = {false, false};
        std::array<bool, 2> rising = {false, false};

        // ---- Pass 1: per-window metrics for both BSSs ----------------------
        for (int b = 0; b < 2; ++b)
        {
            auto& st = (*bssStates)[b];

            txDelta[b] = (cumTx[b] >= st.prevCumTx) ? (cumTx[b] - st.prevCumTx) : 0;
            st.prevCumTx = cumTx[b];
            offered[b] = static_cast<double>(txDelta[b]) * 1024.0 * 8.0 /
                         actualWindowDuration / 1e6;

            dr[b] = (offered[b] > 0.1) ? std::min(1.0, goodput[b] / offered[b]) : 1.0;

            const uint64_t macTotal = macEventStats[b].acked + macEventStats[b].nacked;
            nackRatio[b] = (macTotal > 0)
                               ? static_cast<double>(macEventStats[b].nacked) / macTotal
                               : 0.0;

            resetsWin[b] = g_obssResetCount[b] - st.prevResets;
            st.prevResets = g_obssResetCount[b];

            // Use the first step as an early test when MAC failures persist.
            // Do not let NACK alone push the threshold to the top of the ladder.
            st.nackStreak = (macTotal >= kMinMacSamples && nackRatio[b] >= kWatchNack)
                                ? std::min(st.nackStreak + 1, kNackWindows) : 0;
            const bool watch = (rungOf(st.currentObssPd) == 0 && st.nackStreak >= kNackWindows);
            needRelief[b] = (offered[b] > 0.1) &&
                            (watch || dr[b] < kDrRelief || delayMs[b] > kDelayReliefMs ||
                             queueOccupancy[b] >= kQueueRelief);

            const bool changed =
                !st.hasPrevOffered ||
                std::abs(offered[b] - st.prevOffered) >
                    kLoadChangeFrac * std::max(st.prevOffered, 1.0);
            falling[b] = changed && st.hasPrevOffered && offered[b] < st.prevOffered;
            rising[b] = changed && st.hasPrevOffered && offered[b] > st.prevOffered;
            regimeChange = regimeChange || changed;
            st.prevOffered = offered[b];
            st.hasPrevOffered = true;
        }

        // Pooled (both-BSS) window metrics used by every decision
        const double totOffered = offered[0] + offered[1];
        const double gn = (totOffered > 0.1)
                              ? std::min(1.0, (goodput[0] + goodput[1]) / totOffered)
                              : 1.0;
        const double nackNum = static_cast<double>(macEventStats[0].nacked +
                                                   macEventStats[1].nacked);
        const double nackDen = nackNum + static_cast<double>(macEventStats[0].acked +
                                                             macEventStats[1].acked);
        const double meanDelayBoth = 0.5 * (delayMs[0] + delayMs[1]);

        if (regimeChange)
        {
            g_shiftOld = -1;
            g_yieldCount = 0;
            g_b4Token = -1;      // any running evaluation is invalid
            g_b4HarmRung = 99;   // knowledge belongs to the old load regime
        }
        if (currentWindowIdx >= g_b4HarmExpire)
        {
            g_b4HarmRung = 99;
        }

        for (int b = 0; b < 2; ++b)
        {
            auto& st = (*bssStates)[b];
            const int rung = rungOf(st.currentObssPd);
            eligible[b] = needRelief[b] && rung < kTopRung && (rung + 1) < g_b4HarmRung;
        }

        // Decide before processing either BSS. Only interrupt baseline collection.
        int yielded = -1;
        if (g_yieldBaseline && !regimeChange && g_shiftOld >= 0 && g_b4Token == g_shiftOld)
        {
            const int old = g_shiftOld;
            const int next = 1 - old;
            auto& owner = (*bssStates)[old];
            const auto& peer = (*bssStates)[next];
            const bool ready = owner.phase == BssControllerState::BASELINE &&
                               peer.phase == BssControllerState::IDLE && peer.settleLeft == 0 &&
                               eligible[next] && txDelta[next] > 0 && offered[next] > offered[old] &&
                               queueOccupancy[old] <= 0.25 && queueOccupancy[next] >= 0.50;
            g_yieldCount = ready ? g_yieldCount + 1 : 0;
            if (g_yieldCount >= 2)
            {
                yielded = old;
                owner.phase = BssControllerState::IDLE;
                owner.phaseCount = 0;
                owner.lowPressureCount = 0;
                owner.overloadStreak = 0;
                owner.carryValid = false;
                g_b4Token = -1;
                g_b4NextTurn = next;
                g_shiftOld = -1;
                g_yieldCount = 0;
            }
        }
        else
        {
            g_yieldCount = 0;
        }

        static const char* const kPhaseNames[4] = {"IDLE", "BASELINE", "STEP", "PROBE"};

        // ---- Pass 2: per-BSS decision -------------------------------------
        for (int b = 0; b < 2; ++b)
        {
            const int nb = 1 - b;
            auto& st = (*bssStates)[b];
            NetDeviceContainer targetDevices =
                (b == 0) ? bss1AdaptiveDevices : bss2AdaptiveDevices;

            const double oldLevel = st.currentObssPd;
            double newLevel = oldLevel;
            std::string action = "HOLD";
            std::string reason = "MONITORING";
            std::string evalStatus = "NONE";

            auto applyLevel = [&](double level) {
                if (std::abs(level - st.currentObssPd) > 1e-9)
                {
                    SetObssPdLevelForDevices(targetDevices, level);
                    st.prevObssPd = st.currentObssPd;
                    st.currentObssPd = level;
                    g_b4LevelSeq++;
                    g_b4LastChangeWindow = currentWindowIdx;
                }
                newLevel = level;
            };

            auto baseMean = [&]() {
                return (st.baseN > 0) ? st.baseG / st.baseN : 1.0;
            };
            auto baseNack = [&]() {
                return (st.baseNackDen > 0.0) ? st.baseNackNum / st.baseNackDen : 0.0;
            };
            auto variance = [&](double sum, double sum2, uint32_t n, double fallback) {
                if (n < 2)
                {
                    return fallback;
                }
                const double m = sum / n;
                return std::max(0.0, (sum2 - n * m * m) / (n - 1));
            };

            // finish an evaluation. carryMode: 0 none, 1 keep old baseline,
            // 2 promote the probe epoch to be the next baseline
            auto conclude = [&](bool revert, const std::string& why, int carryMode) {
                const int probeRung = rungOf(st.probeLevel);
                reason = why;
                if (revert)
                {
                    applyLevel(st.baseLevel);
                    g_b4HarmRung = std::min(g_b4HarmRung, probeRung);
                    g_b4HarmExpire = currentWindowIdx + kHarmMemoryWindows;
                    action = "ROLLBACK";
                    evalStatus = "ROLLED_BACK";
                    st.carryValid = false;
                }
                else
                {
                    action = "KEEP";
                    evalStatus = "KEPT";
                    if (carryMode == 2)
                    {
                        st.baseN = st.probeN;
                        st.baseG = st.probeG;
                        st.baseG2 = st.probeG2;
                        st.baseDelay = st.probeDelay;
                        st.baseNackNum = st.probeNackNum;
                        st.baseNackDen = st.probeNackDen;
                        st.baseResets = st.probeResets;
                    }
                    st.carryValid = (carryMode != 0);
                    st.carrySeq = g_b4LevelSeq;
                    st.carryWindow = currentWindowIdx;
                }
                st.phase = BssControllerState::IDLE;
                st.phaseCount = 0;
                st.lowPressureCount = 0;
                g_b4Token = -1;
                g_b4NextTurn = nb;
            };

            if (regimeChange)
            {
                // Do not protect the previously busy side when demand reverses.
                if (falling[b] && rising[nb] && offered[b] < offered[nb])
                {
                    if (st.currentObssPd > kMinObssPd)
                    {
                        applyLevel(kMinObssPd);
                        action = "DECREASE";
                    }
                    g_shiftOld = b;
                    reason = "SHIFT_RELEASE_OLD_BSS";
                    evalStatus = "DISCARDED";
                    g_b4NextTurn = nb;
                }
                else if (st.phase == BssControllerState::STEP ||
                         st.phase == BssControllerState::PROBE)
                {
                    // Throw away the comparison across load regimes. Only retain an
                    // active first step supported by data from BEFORE the change.
                    const double oldProbeGn = st.probeN ? st.probeG / st.probeN : 0.0;
                    const double oldProbeD = st.probeN ? st.probeDelay / st.probeN : 0.0;
                    const double oldBaseD = st.baseN ? st.baseDelay / st.baseN : 0.0;
                    const bool safeToHold =
                        rungOf(st.probeLevel) == 1 && st.probeN > 0 && st.probeResets > 0 &&
                        oldProbeGn + kRetainTolerance >= baseMean() &&
                        oldProbeD <= std::max(oldBaseD * 1.25, oldBaseD + 5.0);
                    if (safeToHold)
                    {
                        action = "HOLD";
                        reason = "LOAD_CHANGED_RETAIN_FIRST_STEP";
                    }
                    else
                    {
                        applyLevel(st.baseLevel);
                        action = "ROLLBACK";
                        reason = "LOAD_CHANGED_EVAL_DISCARDED";
                    }
                    evalStatus = "DISCARDED";
                }
                else
                {
                    reason = "LOAD_CHANGED_RESET";
                }
                st.phase = BssControllerState::IDLE;
                st.phaseCount = 0;
                st.settleLeft = kSettleWindows;
                st.nackStreak = 0;
                st.lowPressureCount = 0;
                st.carryValid = false;
            }
            else if (b == yielded)
            {
                action = "DEFER";
                reason = "YIELD_BASELINE_AFTER_SHIFT";
                evalStatus = "DISCARDED";
            }
            else if (rxPkts[b] == 0 && txDelta[b] == 0 && queuePackets[b] == 0)
            {
                action = "NO_TRAFFIC";
                reason = "NO_PACKETS";
            }
            else if (st.settleLeft > 0)
            {
                st.settleLeft--;
                reason = "SETTLING_AFTER_LOAD_CHANGE";
            }
            else if (st.phase == BssControllerState::IDLE)
            {
                const int rung = rungOf(st.currentObssPd);
                if (needRelief[b])
                {
                    st.lowPressureCount = 0;
                    if (rung >= kTopRung)
                    {
                        reason = "AT_MAX_LEVEL";
                    }
                    else if (rung + 1 >= g_b4HarmRung)
                    {
                        reason = "HARM_MEMORY_BLOCKS_RUNG";
                    }
                    else if (g_b4Token != -1 && g_b4Token != b)
                    {
                        action = "DEFER";
                        reason = "OTHER_BSS_EVALUATING";
                    }
                    else if (!(g_b4NextTurn == b || !eligible[nb]))
                    {
                        action = "DEFER";
                        reason = "NEIGHBOR_HAS_TURN";
                    }
                    else
                    {
                        g_b4Token = b;
                        st.phase = BssControllerState::BASELINE;
                        st.phaseCount = 0;
                        st.baseLevel = st.currentObssPd;
                        const bool reuse = st.carryValid &&
                                           st.carrySeq == g_b4LevelSeq &&
                                           currentWindowIdx <= st.carryWindow + kCarryMaxAgeWindows;
                        st.overloadStreak = 0;
                        st.freshBaseline = !reuse;
                        if (reuse)
                        {
                            reason = "START_REUSE_BASELINE";
                        }
                        else
                        {
                            st.baseN = 0;
                            st.baseG = st.baseG2 = st.baseDelay = 0.0;
                            st.baseNackNum = st.baseNackDen = 0.0;
                            st.baseResets = 0;
                            reason = "START_BASELINE";
                        }
                        st.carryValid = false;
                        action = "OBSERVE";
                        evalStatus = "PENDING";
                    }
                }
                else
                {
                    st.lowPressureCount++;
                    reason = "NO_RELIEF_NEEDED";
                    if (st.lowPressureCount >= kDecayWindows && rung > 0 && g_b4Token == -1)
                    {
                        applyLevel(levelOf(rung - 1));
                        st.carryValid = false;
                        action = "DECREASE";
                        reason = "PRESSURE_GONE_STEP_DOWN";
                        st.lowPressureCount = 0;
                    }
                }
            }
            else if (st.phase == BssControllerState::BASELINE)
            {
                action = "OBSERVE";
                evalStatus = "PENDING";
                // the first window after ANY level change is a transient: skip it
                const bool transient = (currentWindowIdx == g_b4LastChangeWindow + 1);
                if (st.baseN < kBaselineWindows && !transient)
                {
                    st.baseN++;
                    st.baseG += gn;
                    st.baseG2 += gn * gn;
                    st.baseDelay += meanDelayBoth;
                    st.baseNackNum += nackNum;
                    st.baseNackDen += nackDen;
                    st.baseResets += resetsWin[b];
                    reason = "BASELINE_WINDOW_" + std::to_string(st.baseN);
                }
                else
                {
                    reason = "BASELINE_TRANSIENT_SKIPPED";
                }

                const bool fast = FastBaselineReady(
                    g_fastBaseline, st.freshBaseline, !transient && st.baseN < kBaselineWindows,
                    queueOccupancy[b], dr[b], nackRatio[b],
                    macEventStats[b].acked + macEventStats[b].nacked,
                    kMinMacSamples, kWatchNack, st.overloadStreak);
                if (st.baseN >= kBaselineWindows || fast)
                {
                    const int rung = rungOf(st.currentObssPd);
                    if (rung >= kTopRung || rung + 1 >= g_b4HarmRung)
                    {
                        reason = "NO_ELIGIBLE_RUNG";
                        evalStatus = "NONE";
                        st.phase = BssControllerState::IDLE;
                        st.lowPressureCount = 0;
                        g_b4Token = -1;
                        g_b4NextTurn = nb;
                    }
                    else
                    {
                        st.baseLevel = st.currentObssPd;
                        st.probeLevel = levelOf(rung + 1);
                        applyLevel(st.probeLevel);
                        st.phase = BssControllerState::STEP;
                        st.phaseCount = 0;
                        st.probeN = 0;
                        st.probeWindowsSeen = 0;
                        st.probeG = st.probeG2 = st.probeDelay = 0.0;
                        st.probeNackNum = st.probeNackDen = 0.0;
                        st.probeResets = 0;
                        action = "INCREASE";
                        reason = fast ? "FAST_OVERLOAD_PROBE" : "PROBE_ONE_RUNG_UP";
                        evalStatus = "STARTED_EVAL";
                    }
                }
            }
            else if (st.phase == BssControllerState::STEP)
            {
                // First window at the new level: harm guard only, not part of the gain
                st.probeWindowsSeen++;
                st.probeResets += resetsWin[b];
                const double bm = baseMean();
                const double drop = (bm - gn) / std::max(bm, 0.05);
                const double nackJump = ((nackDen > 0.0) ? nackNum / nackDen : 0.0) - baseNack();
                const bool harm = (drop > kHarmDropFirstWindow) ||
                                  (drop > kHarmDropSoft && nackJump > kHarmNackJump);
                if (harm)
                {
                    conclude(true, "EARLY_ABORT_HARM_FIRST_WINDOW", 0);
                }
                else
                {
                    action = "OBSERVE";
                    reason = "STEP_WINDOW_OK";
                    evalStatus = "PENDING";
                    st.phase = BssControllerState::PROBE;
                    st.phaseCount = 0;
                }
            }
            else // PROBE
            {
                st.probeWindowsSeen++;
                st.probeN++;
                st.probeG += gn;
                st.probeG2 += gn * gn;
                st.probeDelay += meanDelayBoth;
                st.probeNackNum += nackNum;
                st.probeNackDen += nackDen;
                st.probeResets += resetsWin[b];

                const double bm = baseMean();
                const double dropWin = (bm - gn) / std::max(bm, 0.05);
                const double dropMean = (bm - st.probeG / st.probeN) / std::max(bm, 0.05);
                const bool harmNow = (dropWin > kHarmDropSingleCatastrophic) ||
                                     (st.probeN >= 2 && dropMean > kHarmDropRunningMean);

                if (harmNow)
                {
                    conclude(true, "EARLY_ABORT_HARM", 0);
                }
                else if (st.probeWindowsSeen >= 2 && st.baseResets == 0 && st.probeResets == 0)
                {
                    conclude(false, "RUNG_INEFFECTIVE_SHORTCUT", 1);
                }
                else if (st.probeN >= kProbeWindows)
                {
                    const double mB = baseMean();
                    const double mP = st.probeG / st.probeN;
                    const double vB = variance(st.baseG, st.baseG2, st.baseN, 0.0);
                    const double vP = variance(st.probeG, st.probeG2, st.probeN, vB);
                    const double se = std::sqrt(vB / std::max<uint32_t>(st.baseN, 1) +
                                                vP / st.probeN);
                    const double gain = mP - mB;
                    const double thr = std::max(kMinGain, kSeMultiplier * se);

                    const double baseD = (st.baseN > 0) ? st.baseDelay / st.baseN : 0.0;
                    const double probeD = st.probeDelay / st.probeN;
                    const bool delayHarm =
                        (baseD < kDelayInformativeMs) &&
                        (probeD > std::max(kDelayGuardRatio * baseD, baseD + kDelayGuardAbsMs));

                    const double baseRate = static_cast<double>(st.baseResets) /
                                            std::max<uint32_t>(st.baseN, 1);
                    const double probeRate = static_cast<double>(st.probeResets) /
                                             std::max<uint32_t>(st.probeWindowsSeen, 1);
                    const bool effective = probeRate > baseRate * 1.10 + 1.0;

                    if (delayHarm)
                    {
                        conclude(true, "DELAY_GUARD_HARM", 0);
                    }
                    else if (!effective)
                    {
                        conclude(false, "RUNG_INEFFECTIVE_KEPT", 1);
                    }
                    // Near full delivery, capped Gn has little headroom.
                    // Accept a meaningful delay improvement at near-constant Gn.
                    else if (mB >= kNearFullDelivery && gain >= -kMaxGoodputCost &&
                             baseD - probeD >= std::max(kDelayGainMs, kDelayGainRatio * baseD))
                    {
                        conclude(false, "DELAY_GAIN_KEPT", 2);
                    }
                    else if (gain > thr)
                    {
                        conclude(false, "IMPROVED_KEPT", 2);
                    }
                    else if (gain < -thr)
                    {
                        conclude(true, "HARMFUL_REVERTED", 0);
                    }
                    else
                    {
                        conclude(true, "NO_SIGNIFICANT_GAIN_REVERTED", 0);
                    }
                }
                else
                {
                    action = "OBSERVE";
                    reason = "PROBE_WINDOW_" + std::to_string(st.probeN);
                    evalStatus = "PENDING";
                }
            }

            if (baseline4ControlFile.is_open())
            {
                baseline4ControlFile
                    << windowStart << "," << windowEnd << "," << (b + 1) << ","
                    << goodput[b] << "," << delayMs[b] << ","
                    << 100.0 * (1.0 - dr[b]) << ","
                    << oldLevel << "," << newLevel << ","
                    << action << "," << reason << "," << evalStatus << ","
                    << offered[b] << "," << dr[b] << "," << nackRatio[b] << ","
                    << queueOccupancy[b] << "," << gn << ","
                    << resetsWin[b] << "," << kPhaseNames[st.phase] << "\n";
            }

            std::cout << "[B4-Shift][BSS" << (b + 1) << "] "
                      << "Offered: " << offered[b] << " Mbps, GP: " << goodput[b]
                      << " Mbps, DR: " << dr[b] << ", Gn(total): " << gn
                      << ", Delay: " << delayMs[b]
                      << " ms, Q: " << queueOccupancy[b] * 100.0 << "%"
                      << ", NACK: " << nackRatio[b] << ", resets: " << resetsWin[b]
                      << " | OBSS/PD: " << oldLevel << " -> " << newLevel << " dBm"
                      << " | " << action << " (" << reason << ")" << std::endl;
        }
    }

    // M2: Snapshot MAC events for the current window
MacEventStats bss1Mac = macEventStats[0];
MacEventStats bss2Mac = macEventStats[1];

// Reset counters for the next window
macEventStats[0] = MacEventStats{};
macEventStats[1] = MacEventStats{};

    qosWindowFile << windowStart << "," << windowEnd << ","
              << bss1Received << "," << bss1Goodput << ","
              << bss1MeanDelayMs << ","
              << bss2Received << "," << bss2Goodput << ","
              << bss2MeanDelayMs << ","
              << queuePackets[0] << "," << queueBytes[0] << ","
              << queuePackets[1] << "," << queueBytes[1] << ","
              << bss1Mac.acked << "," << bss1Mac.nacked << ","
              << bss1Mac.dropped << "," << bss1Mac.responseTimeout << ","
              << bss2Mac.acked << "," << bss2Mac.nacked << ","
              << bss2Mac.dropped << "," << bss2Mac.responseTimeout
              << "\n";
    std::cout << "[QoS Window " << windowStart << "-" << windowEnd << "s]"
              << " BSS1: " << bss1Goodput << " Mbps, delay: "
              << bss1MeanDelayMs << " ms"
              << " | BSS2: " << bss2Goodput << " Mbps, delay: "
              << bss2MeanDelayMs << " ms" << std::endl;

    if (windowEnd < simDuration + 1.0)
    {
        Simulator::Schedule(
            Seconds(windowEnd - windowStart),
            &RecordQosWindow,
            serverApps, monitor, classifier,
            currentReceived, currentFlowRx, currentDelayNs,
            windowEnd, simDuration, baseline3, adaptiveDevices, currentObssPd,
            baseline4, bss1AdaptiveDevices, bss2AdaptiveDevices,
            bssStates, offeredLoad1Mbps, offeredLoad2Mbps,
            ap1NetDevice, ap2NetDevice);
    }
    else
    {
        qosWindowFile.close();

        if (baseline3ControlFile.is_open())
        {
            baseline3ControlFile.close();
        }
        if (baseline4ControlFile.is_open())
        {
            baseline4ControlFile.close();
        }
    }
}


int main(int argc, char* argv[])
{
    double obssPd = -82.0;
    bool runtimeTest = false;
    bool phyTest = false;
    bool baseline3 = false;
    bool baseline4 = false;
    double interval1 = 1.0;
    double interval2 = 1.0;
    double apDistance = 35.0;
    std::string scenario = "S1";
    double simDuration = 10.0;
    uint32_t s3Mode = 1;
    double s3PeakInterval = 0.25;
    double s2ChangeTime = 5.0;
    double s2Interval1 = 0.35;
    double s2Interval2 = 1.0;

    CommandLine cmd(__FILE__);
    cmd.AddValue("yieldBaseline", "Yield baseline after a traffic shift", g_yieldBaseline);
    cmd.AddValue("fastBaseline", "Allow early probing under sustained overload", g_fastBaseline);
    cmd.AddValue("obssPd", "OBSS/PD threshold in dBm", obssPd);
    cmd.AddValue("runtimeTest",
                 "Enable runtime OBSS/PD test",
                 runtimeTest);
    cmd.AddValue("phyTest",
                 "Enable PHY transmission monitoring",
                 phyTest);
    cmd.AddValue("baseline3",
             "Enable basic delay-based adaptive OBSS/PD",
             baseline3);
    cmd.AddValue("baseline4",
             "Enable proposed QoS-aware adaptive OBSS/PD",
             baseline4);
    cmd.AddValue("interval1",
                 "UDP packet interval in BSS1 (ms)",
                 interval1);

    cmd.AddValue("interval2",
                 "UDP packet interval in BSS2 (ms)",
                 interval2);
    cmd.AddValue("apDistance", "Distance between AP1 and AP2 (m)", apDistance);
    cmd.AddValue("scenario", "Traffic scenario: S1, S2, or S3", scenario);
    cmd.AddValue("simDuration", "Simulation stop time in seconds", simDuration);
    cmd.AddValue("s3Mode", "S3 pattern", s3Mode);
    cmd.AddValue("s3PeakInterval", "Peak UDP interval in ms", s3PeakInterval);
    cmd.AddValue("s2ChangeTime", "Time when S2 surge occurs", s2ChangeTime);
    cmd.AddValue("s2Interval1", "BSS1 interval after surge in S2", s2Interval1);
    cmd.AddValue("s2Interval2", "BSS2 interval after surge in S2", s2Interval2);

    cmd.Parse(argc, argv);
    if (scenario == "S3" && simDuration == 10.0) { simDuration = 15.0; }

    if (baseline3)
{
    obssPd = -82.0;
}
    if (baseline4)
{
    obssPd = -82.0;
}

NS_ABORT_MSG_IF(baseline3 && baseline4,
                "Cannot enable Baseline 3 and Baseline 4 together");
    NS_ABORT_MSG_IF(
    baseline3 && runtimeTest,
    "Baseline 3 cannot run together with runtimeTest");

    NS_ABORT_MSG_IF(
        !std::isfinite(interval1) ||
        !std::isfinite(interval2) ||
        interval1 <= 0 || interval2 <= 0,
        "UDP intervals must be finite and positive");

    std::cout << "\n===== OFFERED LOAD CONFIGURATION =====\n";

    std::cout << "BSS1 interval: "
              << interval1 << " ms\n";

    std::cout << "BSS2 interval: "
              << interval2 << " ms\n";

    std::cout << "BSS1 offered load: "
              << 24.576 / interval1 << " Mbps\n";

    std::cout << "BSS2 offered load: "
              << 24.576 / interval2 << " Mbps\n";

    std::cout << "Total offered load: "
              << 24.576 / interval1
                 + 24.576 / interval2
              << " Mbps\n";

    // =====================================================
    // 1. CREATE NODES
    // =====================================================

    NodeContainer apNodes;
    apNodes.Create(2);

    NodeContainer staNodes1;
    staNodes1.Create(3);

    NodeContainer staNodes2;
    staNodes2.Create(3);

    // =====================================================
    // 2. CONFIGURE WI-FI 7 AND OBSS/PD
    // =====================================================

    WifiHelper wifi;

    wifi.SetStandard(WIFI_STANDARD_80211be);

        wifi.SetObssPdAlgorithm(
        "ns3::ConstantObssPdAlgorithm",
        "ObssPdLevel", DoubleValue(obssPd));

    WifiMacHelper mac;

    YansWifiChannelHelper channel =
        YansWifiChannelHelper::Default();

    YansWifiPhyHelper phy;

    // All devices share the same wireless channel
    phy.SetChannel(channel.Create());

    phy.Set(
        "ChannelSettings",
        StringValue("{36, 20, BAND_5GHZ, 0}"));

    // =====================================================
    // 3. CONFIGURE SSIDs
    // =====================================================

    Ssid ssid1 = Ssid("BSS-1");
    Ssid ssid2 = Ssid("BSS-2");

    // =====================================================
    // 4. INSTALL STA DEVICES
    // =====================================================

    mac.SetType(
        "ns3::StaWifiMac",
        "Ssid", SsidValue(ssid1));

    NetDeviceContainer staDevices1 =
        wifi.Install(phy, mac, staNodes1);

    mac.SetType(
        "ns3::StaWifiMac",
        "Ssid", SsidValue(ssid2));

    NetDeviceContainer staDevices2 =
        wifi.Install(phy, mac, staNodes2);

    // =====================================================
    // 5. INSTALL AP DEVICES
    // =====================================================

    mac.SetType(
        "ns3::ApWifiMac",
        "Ssid", SsidValue(ssid1));

    NetDeviceContainer apDevices1 =
        wifi.Install(phy, mac, apNodes.Get(0));

    mac.SetType(
        "ns3::ApWifiMac",
        "Ssid", SsidValue(ssid2));

    NetDeviceContainer apDevices2 =
        wifi.Install(phy, mac, apNodes.Get(1));

    NetDeviceContainer adaptiveDevices;
adaptiveDevices.Add(apDevices1);
adaptiveDevices.Add(apDevices2);
adaptiveDevices.Add(staDevices1);
adaptiveDevices.Add(staDevices2);

// Separate adaptive device groups for proposed algorithm
NetDeviceContainer bss1AdaptiveDevices;
bss1AdaptiveDevices.Add(apDevices1);
bss1AdaptiveDevices.Add(staDevices1);

NetDeviceContainer bss2AdaptiveDevices;
bss2AdaptiveDevices.Add(apDevices2);
bss2AdaptiveDevices.Add(staDevices2);
    // =====================================================
    // 6. CONFIGURE BSS COLORING
    // =====================================================

    auto SetBssColor = [](NetDeviceContainer devices,
                          uint8_t color)
    {
        for (uint32_t i = 0; i < devices.GetN(); i++)
        {
            Ptr<WifiNetDevice> device =
                DynamicCast<WifiNetDevice>(
                    devices.Get(i));

            NS_ABORT_MSG_IF(
                !device,
                "Wi-Fi device not found");

            Ptr<HeConfiguration> heConfig =
                device->GetHeConfiguration();

            NS_ABORT_MSG_IF(
                !heConfig,
                "HE configuration not found");

            heConfig->m_bssColor = color;
        }
    };

    // BSS 1: Color = 1
    SetBssColor(apDevices1, 1);
    SetBssColor(staDevices1, 1);

    // BSS 2: Color = 2
    SetBssColor(apDevices2, 2);
    SetBssColor(staDevices2, 2);

// Verify BSS Color configuration
auto CheckBssColor = [](NetDeviceContainer devices,
                        uint8_t expectedColor)
{
    for (uint32_t i = 0; i < devices.GetN(); i++)
    {
        Ptr<WifiNetDevice> device =
            DynamicCast<WifiNetDevice>(devices.Get(i));

        Ptr<HeConfiguration> heConfig =
            device->GetHeConfiguration();

        NS_ABORT_MSG_IF(
            !heConfig,
            "HE configuration not found");

        uint8_t actualColor = heConfig->m_bssColor;

        NS_ABORT_MSG_IF(
            actualColor != expectedColor,
            "Incorrect BSS Color");

        std::cout
            << "Node " << device->GetNode()->GetId()
            << " | BSS Color: "
            << static_cast<uint32_t>(actualColor)
            << std::endl;
    }
};

CheckBssColor(apDevices1, 1);
CheckBssColor(staDevices1, 1);

CheckBssColor(apDevices2, 2);
CheckBssColor(staDevices2, 2);

    std::cout << "BSS 1 Color: 1" << std::endl;
    std::cout << "BSS 2 Color: 2" << std::endl;

// =====================================================
// CONNECT OBSS/PD RESET TRACE
// =====================================================

auto ConnectObssPdTrace = [](NetDeviceContainer devices)
{
    for (uint32_t i = 0; i < devices.GetN(); i++)
    {
        Ptr<WifiNetDevice> device =
            DynamicCast<WifiNetDevice>(devices.Get(i));

        NS_ABORT_MSG_IF(!device, "Wi-Fi device not found");

Ptr<WifiPhy> wifiPhy = device->GetPhy();

auto hePhy =
    std::dynamic_pointer_cast<HePhy>(
        wifiPhy->GetPhyEntity(WIFI_MOD_CLASS_HE));

NS_ABORT_MSG_IF(!hePhy, "HE PHY not found");

Ptr<ObssPdAlgorithm> algorithm =
    hePhy->GetObssPdAlgorithm();

        NS_ABORT_MSG_IF(!algorithm, "OBSS/PD algorithm not found");

        algorithm->TraceConnectWithoutContext(
            "Reset",
            MakeCallback(&ObssPdResetCallback));
    }
};

ConnectObssPdTrace(apDevices1);
ConnectObssPdTrace(staDevices1);

ConnectObssPdTrace(apDevices2);
ConnectObssPdTrace(staDevices2);

// M2: Connect MAC event traces on APs only
Ptr<WifiNetDevice> ap1MacDevice =
    DynamicCast<WifiNetDevice>(apDevices1.Get(0));

Ptr<WifiNetDevice> ap2MacDevice =
    DynamicCast<WifiNetDevice>(apDevices2.Get(0));

NS_ABORT_MSG_IF(!ap1MacDevice || !ap2MacDevice,
                "Cannot get AP devices for MAC monitoring");

ConnectMacEventTraces(ap1MacDevice->GetMac(), 0);
ConnectMacEventTraces(ap2MacDevice->GetMac(), 1);
    // =====================================================
    // 7. VERIFY SHARED WIRELESS CHANNEL
    // =====================================================

    Ptr<WifiNetDevice> ap1 =
        DynamicCast<WifiNetDevice>(
            apDevices1.Get(0));

    Ptr<WifiNetDevice> ap2 =
        DynamicCast<WifiNetDevice>(
            apDevices2.Get(0));

    Ptr<YansWifiPhy> phy1 =
        DynamicCast<YansWifiPhy>(
            ap1->GetPhy(0));

    Ptr<YansWifiPhy> phy2 =
        DynamicCast<YansWifiPhy>(
            ap2->GetPhy(0));

    NS_ABORT_MSG_IF(
        !phy1 || !phy2,
        "AP PHY is not YansWifiPhy");

    bool sharedChannel =
        (phy1->GetChannel() == phy2->GetChannel());

    std::cout
        << "AP1 and AP2 share channel: "
        << (sharedChannel ? "YES" : "NO")
        << std::endl;

    NS_ABORT_MSG_IF(
        !sharedChannel,
        "APs are not sharing the same channel");

    // =====================================================
    // 8. CONFIGURE MOBILITY
    // =====================================================

    NodeContainer allNodes;

    allNodes.Add(apNodes);
    allNodes.Add(staNodes1);
    allNodes.Add(staNodes2);

    MobilityHelper mobility;

    Ptr<ListPositionAllocator> positions =
        CreateObject<ListPositionAllocator>();

    // AP positions
    positions->Add(Vector(0, 0, 0));
    positions->Add(Vector(apDistance, 0, 0));

    // BSS 1 stations
    positions->Add(Vector(2, 0, 0));
    positions->Add(Vector(4, 3, 0));
    positions->Add(Vector(7, -2, 0));

    // BSS 2 stations
    positions->Add(Vector(apDistance - 2.0, 0, 0));
    positions->Add(Vector(apDistance + 3.0, 3, 0));
    positions->Add(Vector(apDistance + 7.0, -2, 0));

    mobility.SetPositionAllocator(positions);

    mobility.SetMobilityModel(
        "ns3::ConstantPositionMobilityModel");

    mobility.Install(allNodes);

    // =====================================================
    // 9. INSTALL INTERNET STACK
    // =====================================================

    InternetStackHelper internet;

    internet.Install(allNodes);
// =====================================================
// 10. ASSIGN IP ADDRESSES FOR TWO BSS
// =====================================================

Ipv4AddressHelper address;

// BSS 1: 10.1.1.0/24
NetDeviceContainer bss1Devices;
bss1Devices.Add(apDevices1);
bss1Devices.Add(staDevices1);

address.SetBase("10.1.1.0", "255.255.255.0");

Ipv4InterfaceContainer interfaces1 =
    address.Assign(bss1Devices);

// BSS 2: 10.1.2.0/24
NetDeviceContainer bss2Devices;
bss2Devices.Add(apDevices2);
bss2Devices.Add(staDevices2);

address.SetBase("10.1.2.0", "255.255.255.0");

Ipv4InterfaceContainer interfaces2 =
    address.Assign(bss2Devices);

    // =====================================================
    // 11. CONFIGURE UDP DOWNLINK TRAFFIC
    // =====================================================

    ApplicationContainer serverApps;
    ApplicationContainer clientApps;

    uint16_t port = 9000;

    for (uint32_t i = 0; i < 6; i++)
    {

        UdpServerHelper server(port + i);

        Ptr<Node> staNode =
            (i < 3)
                ? staNodes1.Get(i)
                : staNodes2.Get(i - 3);

        serverApps.Add(
            server.Install(staNode));

Ipv4Address destinationAddress =
    (i < 3)
        ? interfaces1.GetAddress(i + 1)
        : interfaces2.GetAddress(i - 2);

UdpClientHelper client(
    destinationAddress,
    port + i);

        client.SetAttribute(
            "MaxPackets",
            UintegerValue(1000000));

        // One packet every 1 ms
        client.SetAttribute(
            "Interval",
            TimeValue(
            Seconds(
                ((i < 3) ? interval1 : interval2)
                / 1000.0)));

        // UDP payload size
        client.SetAttribute(
            "PacketSize",
            UintegerValue(1024));

        Ptr<Node> apNode =
            (i < 3)
                ? apNodes.Get(0)
                : apNodes.Get(1);

        clientApps.Add(
            client.Install(apNode));
    }

    // =====================================================
    // 11. APPLICATION START / STOP TIMES
    // =====================================================

    serverApps.Start(Seconds(0.5));
    serverApps.Stop(Seconds(simDuration + 1.0));

    clientApps.Start(Seconds(1.0));
    clientApps.Stop(Seconds(simDuration));

    if (scenario == "S3")
    {
        std::cout << "[S3 CONFIG] mode=" << s3Mode << ", peak=" << s3PeakInterval << std::endl;
        for (uint32_t i = 0; i < 6; i++)
        {
            Ptr<UdpClient> udpClient = DynamicCast<UdpClient>(clientApps.Get(i));
            NS_ABORT_MSG_IF(!udpClient, "UdpClient not found for S3");
            double ivAt5 = (s3Mode == 2) ? s3PeakInterval : ((s3Mode == 4) ? ((i < 3) ? 0.25 : 0.50) : ((i < 3) ? s3PeakInterval : 1.0));
            double ivAt10 = (s3Mode == 1) ? ((i < 3) ? 1.0 : s3PeakInterval) : ((s3Mode == 2) ? 0.80 : ((s3Mode == 3) ? 1.0 : ((i < 3) ? 0.60 : 0.25)));
            Simulator::Schedule(Seconds(5.0), &UdpClient::SetAttribute, udpClient, "Interval", TimeValue(Seconds(ivAt5 / 1000.0)));
            Simulator::Schedule(Seconds(10.0), &UdpClient::SetAttribute, udpClient, "Interval", TimeValue(Seconds(ivAt10 / 1000.0)));
        }
    }

    if (scenario == "S2")
    {
        std::cout << "[S2 CONFIG] Sudden traffic change at t = " << s2ChangeTime
                  << " s | New BSS1 interval: " << s2Interval1
                  << " ms, New BSS2 interval: " << s2Interval2 << " ms" << std::endl;

        for (uint32_t i = 0; i < 6; i++)
        {
            Ptr<UdpClient> udpClient = DynamicCast<UdpClient>(clientApps.Get(i));
            NS_ABORT_MSG_IF(!udpClient, "UdpClient not found for S2");
            double newIvMs = (i < 3) ? s2Interval1 : s2Interval2;
            Simulator::Schedule(
                Seconds(s2ChangeTime),
                &UdpClient::SetAttribute,
                udpClient,
                "Interval",
                TimeValue(Seconds(newIvMs / 1000.0)));
        }
    }

     // =====================================================
// 12. INSTALL FLOW MONITOR AND RUN SIMULATION
// =====================================================

FlowMonitorHelper flowmonHelper;

Ptr<FlowMonitor> monitor =
    flowmonHelper.InstallAll();

// =====================================================
// START PER-SECOND QOS MONITORING
// =====================================================

qosWindowFile.open("wifi7-qos-windows.csv");

NS_ABORT_MSG_IF(!qosWindowFile.is_open(),
                "Cannot open QoS window CSV");

qosWindowFile
    << "Window_start_s,Window_end_s,"
    << "BSS1_rx_packets,BSS1_goodput_Mbps,"
    << "BSS1_mean_delay_ms,"
    << "BSS2_rx_packets,BSS2_goodput_Mbps,"
    << "BSS2_mean_delay_ms,"
    << "BSS1_queue_packets,BSS1_queue_bytes,"
    << "BSS2_queue_packets,BSS2_queue_bytes,"
    << "BSS1_acked_mpdus,BSS1_nacked_mpdus,"
    << "BSS1_dropped_mpdus,BSS1_response_timeouts,"
    << "BSS2_acked_mpdus,BSS2_nacked_mpdus,"
    << "BSS2_dropped_mpdus,BSS2_response_timeouts\n";

Ptr<Ipv4FlowClassifier> classifier =
    DynamicCast<Ipv4FlowClassifier>(flowmonHelper.GetClassifier());

NS_ABORT_MSG_IF(!classifier, "IPv4 flow classifier not found");

std::array<uint64_t, 6> initialReceived{};
std::array<uint32_t, 6> initialFlowRx{};
std::array<int64_t, 6> initialDelayNs{};

if (baseline3)
{
    baseline3ControlFile.open("baseline3-control.csv");
    NS_ABORT_MSG_IF(!baseline3ControlFile.is_open(),
                    "Cannot open baseline3-control.csv");

    baseline3ControlFile
        << "Window_start_s,Window_end_s,"
        << "Network_mean_delay_ms,Target_delay_ms,"
        << "Old_OBSS_PD_dBm,New_OBSS_PD_dBm,"
        << "Action,Rx_packets\n";
}

std::array<BssControllerState, 2> initialBssStates;
initialBssStates[0].currentObssPd = obssPd;
initialBssStates[0].prevObssPd = obssPd;
initialBssStates[1].currentObssPd = obssPd;
initialBssStates[1].prevObssPd = obssPd;

if (baseline4)
{
    NetDeviceContainer* bssDeviceSets[2] = {&bss1AdaptiveDevices, &bss2AdaptiveDevices};
    for (uint32_t b = 0; b < 2; ++b)
    {
        for (uint32_t i = 0; i < bssDeviceSets[b]->GetN(); ++i)
        {
            bool connected = GetObssPdAlgorithm(bssDeviceSets[b]->Get(i))
                                 ->TraceConnectWithoutContext(
                                     "Reset",
                                     MakeBoundCallback(&ObssResetCounterCallback, b));
            NS_ABORT_MSG_IF(!connected, "B4-R: Reset trace connection failed");
        }
    }
}

if (baseline4)
{
    baseline4ControlFile.open("baseline4-control.csv");
    NS_ABORT_MSG_IF(!baseline4ControlFile.is_open(),
                    "Cannot open baseline4-control.csv");

    baseline4ControlFile
        << "Window_start_s,Window_end_s,BSS,"
        << "Goodput_Mbps,Mean_delay_ms,Est_loss_percent,"
        << "Old_OBSS_PD_dBm,New_OBSS_PD_dBm,"
        << "Action,Reason,Eval_status,"
        << "Offered_Mbps,Delivery_ratio,Nack_ratio,Queue_occ,Total_Gn,"
        << "Obss_resets,Phase_after\n";
}

double offeredLoad1Mbps = 24.576 / interval1;
double offeredLoad2Mbps = 24.576 / interval2;

Simulator::Schedule(
    Seconds(1.0 + QOS_WINDOW_DURATION),
    &RecordQosWindow,
    serverApps,
    monitor,
    classifier,
    initialReceived,
    initialFlowRx,
    initialDelayNs,
    1.0,
    simDuration,
    baseline3,
    adaptiveDevices,
    obssPd,
    baseline4,
    bss1AdaptiveDevices,
    bss2AdaptiveDevices,
    &initialBssStates,
    offeredLoad1Mbps,
    offeredLoad2Mbps,
    apDevices1.Get(0),
    apDevices2.Get(0));

// M2: Reset MAC counters at 1s before the first 0.2s window.
Simulator::Schedule(
    Seconds(1.0),
    &ResetMacEventCounters);
// =====================================================
// RUNTIME OBSS/PD EXPERIMENT
// =====================================================

if (runtimeTest)
{
    NetDeviceContainer monitoredDevices;

    monitoredDevices.Add(apDevices1);
    monitoredDevices.Add(apDevices2);
    monitoredDevices.Add(staDevices1);
    monitoredDevices.Add(staDevices2);

    for (uint32_t i = 0; i < monitoredDevices.GetN(); i++)
    {
        auto algorithm =
            GetObssPdAlgorithm(monitoredDevices.Get(i));

        algorithm->SetAttribute(
            "ObssPdLevel", DoubleValue(-82.0));

        bool connected = algorithm->TraceConnectWithoutContext(
            "Reset",
            MakeBoundCallback(&DeviceResetCallback, i));

        NS_ABORT_MSG_IF(!connected, "Reset trace connection failed");
    }

    auto ap1Algorithm =
        GetObssPdAlgorithm(apDevices1.Get(0));

    Simulator::Schedule(
        Seconds(1.0),
        &PrintObssStats,
        monitoredDevices);

    Simulator::Schedule(
        Seconds(4.0),
        &PrintObssStats,
        monitoredDevices);

    Simulator::Schedule(
        Seconds(4.0),
        &ChangeObssPdLevel,
        ap1Algorithm, -72.0, 1u);

    Simulator::Schedule(
        Seconds(7.0),
        &PrintObssStats,
        monitoredDevices);

    Simulator::Schedule(
        Seconds(7.0),
        &ChangeObssPdLevel,
        ap1Algorithm, -82.0, 1u);

    Simulator::Schedule(
        Seconds(10.0),
        &PrintObssStats,
        monitoredDevices);
}


// =====================================================
// PHY VERIFICATION EXPERIMENT
// =====================================================

if (phyTest)
{
    phyTraceFile.open("wifi7-phy-trace.csv");

    NS_ABORT_MSG_IF(!phyTraceFile.is_open(),
                    "Cannot open PHY trace CSV");

    phyTraceFile
        << "Time_s,AP,OBSS_PD_dBm,Modulation,Mode,"
        << "MCS,Width_MHz,NSS,TxGain_dB,"
        << "TxPower_dBm,TxPowerWithGain_dBm\n";

    auto device1 =
        DynamicCast<WifiNetDevice>(apDevices1.Get(0));

    auto device2 =
        DynamicCast<WifiNetDevice>(apDevices2.Get(0));

    bool connected1 =
        device1->GetPhy()->TraceConnectWithoutContext(
            "PhyTxPsduBegin",
            MakeBoundCallback(
                &PhyTransmissionCallback, 1u, device1));

    bool connected2 =
        device2->GetPhy()->TraceConnectWithoutContext(
            "PhyTxPsduBegin",
            MakeBoundCallback(
                &PhyTransmissionCallback, 2u, device2));

    NS_ABORT_MSG_IF(!connected1 || !connected2,
                    "PHY trace connection failed");
}

Simulator::Stop(Seconds(simDuration + 1.1));

Simulator::Run();

    if (phyTraceFile.is_open())
    {
        phyTraceFile.close();
    }


monitor->CheckForLostPackets();
monitor->SerializeToXmlFile(
    "wifi7-flowmon.xml",
    true,
    true);
    // =====================================================
    // 13. PRINT SIMULATION RESULTS
    // =====================================================

    std::cout
        << "\n===== WIFI 7 SIMULATION RESULTS =====\n";

    uint64_t totalReceived = 0;

    for (uint32_t i = 0; i < 6; i++)
    {
        Ptr<UdpServer> server =
            DynamicCast<UdpServer>(
                serverApps.Get(i));

        uint64_t received =
            server->GetReceived();

        totalReceived += received;

        double throughput =
            received * 1024.0 * 8.0 / (simDuration - 1.0) / 1e6;

        std::cout
            << "STA " << i + 1
            << " | Received: " << received
            << " packets"
            << " | Throughput: "
            << throughput
            << " Mbps"
            << std::endl;
    }

        // Final packet loss statistics by BSS
    auto finalFlowStats = monitor->GetFlowStats();

    uint64_t bss1Tx = 0, bss1Rx = 0;
    uint64_t bss2Tx = 0, bss2Rx = 0;

    for (const auto& flow : finalFlowStats)
    {
        auto tuple = classifier->FindFlow(flow.first);

        if (tuple.protocol != 17 ||
            tuple.destinationPort < 9000 ||
            tuple.destinationPort > 9005)
        {
            continue;
        }

        uint32_t index = tuple.destinationPort - 9000;

        if (index < 3)
        {
            bss1Tx += flow.second.txPackets;
            bss1Rx += flow.second.rxPackets;
        }
        else
        {
            bss2Tx += flow.second.txPackets;
            bss2Rx += flow.second.rxPackets;
        }
    }

    double bss1Loss = bss1Tx > 0
        ? 100.0 * (bss1Tx - bss1Rx) / bss1Tx : 0.0;

    double bss2Loss = bss2Tx > 0
        ? 100.0 * (bss2Tx - bss2Rx) / bss2Tx : 0.0;

    std::cout << "\n===== FINAL PACKET LOSS =====\n";
    std::cout << "BSS 1 | TX: " << bss1Tx
              << " | RX: " << bss1Rx
              << " | Loss: " << bss1Loss << "%\n";

    std::cout << "BSS 2 | TX: " << bss2Tx
              << " | RX: " << bss2Rx
              << " | Loss: " << bss2Loss << "%\n";

    double totalThroughput =
        totalReceived * 1024.0 * 8.0 / (simDuration - 1.0) / 1e6;

    std::cout
        << "\nTotal received packets: "
        << totalReceived
        << std::endl;

    std::cout
        << "Total throughput: "
        << totalThroughput
        << " Mbps"
        << std::endl;
std::cout << "\n===== OBSS/PD STATISTICS =====\n";

std::cout << "BSS 1 reset events: "
          << obssResetBss1 << "\n";

std::cout << "BSS 2 reset events: "
          << obssResetBss2 << "\n";

std::cout << "Total OBSS/PD reset events: "
          << obssResetBss1 + obssResetBss2
          << "\n";
    // =====================================================
    // 14. CLEAN UP
    // =====================================================

    Simulator::Destroy();

    return 0;
}
