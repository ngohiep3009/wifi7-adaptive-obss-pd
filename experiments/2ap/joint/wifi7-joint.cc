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
#include "joint.h"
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

    if (baseline4 && windowEnd < simDuration)
    {
        static Controller controller;
        auto previous = controller.pd;
        controller.Update(windowEnd, {bss1Goodput,bss2Goodput},
                          {bss1MeanDelayMs,bss2MeanDelayMs}, queueOccupancy,
                          {bss1CumTx,bss2CumTx});
        controller.ApplyPower(ap1Wifi, ap2Wifi);
        if (previous[0] != controller.pd[0])
            SetObssPdLevelForDevices(bss1AdaptiveDevices, controller.pd[0]);
        if (previous[1] != controller.pd[1])
            SetObssPdLevelForDevices(bss2AdaptiveDevices, controller.pd[1]);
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
        "ns3::ObservedPd",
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
