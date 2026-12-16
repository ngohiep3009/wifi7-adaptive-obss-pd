#include <fstream>
#include <array>
#include <algorithm>
#include <string>
#include <cmath>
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
    double safeMaxObssPd = -62.0;
    double prevObssPd = -82.0;
    uint32_t consecutiveGood = 0;
    uint32_t consecutiveViolation = 0;

    bool pendingEval = false;
    uint32_t evalWindowsCount = 0;
    std::string lastAction = "NONE";

    double preGoodput = 0.0;
    double preDelayMs = 0.0;
    double preLossPct = 0.0;
    double preNeighborGoodput = 0.0;
    double preNeighborDelayMs = 0.0;

    double evalGoodputSum = 0.0;
    double evalDelaySum = 0.0;
    double evalLossSum = 0.0;
    double evalNeighborGoodputSum = 0.0;
    double evalNeighborDelaySum = 0.0;

    uint64_t prevCumTx = 0;
    uint64_t prevCumRx = 0;
};

void
RecordQosWindow(ApplicationContainer serverApps,
                Ptr<FlowMonitor> monitor,
                Ptr<Ipv4FlowClassifier> classifier,
                std::array<uint64_t, 6> previousReceived,
                std::array<uint32_t, 6> previousFlowRx,
                std::array<int64_t, 6> previousDelayNs,
                double windowStart,
                bool baseline3,
                NetDeviceContainer adaptiveDevices,
                double currentObssPd,
                bool baseline4,
                NetDeviceContainer bss1AdaptiveDevices,
                NetDeviceContainer bss2AdaptiveDevices,
                std::array<BssControllerState, 2> bssStates,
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

    double bss1Goodput = bss1Received * 1024.0 * 8.0 / 1e6;
    double bss2Goodput = bss2Received * 1024.0 * 8.0 / 1e6;

    double bss1MeanDelayMs = bss1DelayPackets ?
        static_cast<double>(bss1DelayNs) / bss1DelayPackets / 1e6 : 0.0;
    double bss2MeanDelayMs = bss2DelayPackets ?
        static_cast<double>(bss2DelayNs) / bss2DelayPackets / 1e6 : 0.0;

    double windowEnd = windowStart + 1.0;
        // Baseline 3: delay-only adaptive OBSS/PD controller
    if (baseline3 && windowStart < 15.0)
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

    // Baseline 4: Per-BSS QoS-aware adaptive OBSS/PD with 2-window confirmation & rollback
    if (baseline4 && windowStart < 15.0)
    {
        const double targetDelayMs = 10.0;
        const double stepDb = 2.0;
        const double minObssPd = -82.0;
        const double maxObssPd = -62.0;
        const uint32_t confirmWindows = 2;
        const uint32_t evalWindows = 2;

        std::array<double, 2> goodput = {bss1Goodput, bss2Goodput};
        std::array<double, 2> delayMs = {bss1MeanDelayMs, bss2MeanDelayMs};
        std::array<uint64_t, 2> cumTx = {bss1CumTx, bss2CumTx};
        std::array<uint64_t, 2> cumRx = {bss1CumRx, bss2CumRx};
        std::array<uint64_t, 2> rxPkts = {bss1DelayPackets, bss2DelayPackets};
        std::array<double, 2> offeredMbps = {offeredLoad1Mbps, offeredLoad2Mbps};
        std::array<double, 2> estLossPct = {0.0, 0.0};

        // Tinh ty le thieu hut/mat goi trong chinh cua so hien tai (khong cong don hang doi cu)
        for (int b = 0; b < 2; ++b)
        {
            uint64_t txDelta = (cumTx[b] >= bssStates[b].prevCumTx)
                                   ? (cumTx[b] - bssStates[b].prevCumTx)
                                   : 0;
            if (txDelta > 0)
            {
                uint64_t unreceived = (txDelta > rxPkts[b]) ? (txDelta - rxPkts[b]) : 0;
                estLossPct[b] = 100.0 * static_cast<double>(unreceived) / static_cast<double>(txDelta);
            }
            bssStates[b].prevCumTx = cumTx[b];
            bssStates[b].prevCumRx = cumRx[b];
        }

        bool anyPendingEval = bssStates[0].pendingEval || bssStates[1].pendingEval;
        bool adjustmentMadeThisWindow = false;

        for (int b = 0; b < 2; ++b)
        {
            int nb = 1 - b;
            auto& st = bssStates[b];
            NetDeviceContainer targetDevices = (b == 0) ? bss1AdaptiveDevices : bss2AdaptiveDevices;

            double oldLevel = st.currentObssPd;
            double newLevel = oldLevel;
            std::string action = "HOLD";
            std::string reason = "MONITORING";
            std::string evalStatus = "NONE";

            if (rxPkts[b] == 0 && cumTx[b] == 0)
            {
                action = "NO_TRAFFIC";
                reason = "NO_PACKETS";
                if (baseline4ControlFile.is_open())
                {
                    baseline4ControlFile
                        << windowStart << "," << windowEnd << "," << (b + 1) << ","
                        << goodput[b] << "," << delayMs[b] << "," << estLossPct[b] << ","
                        << oldLevel << "," << newLevel << ","
                        << action << "," << reason << "," << evalStatus << "\n";
                }
                continue;
            }

            // Can mo rong Spatial Reuse khi kenh dang bi nghen (Delay > 10ms hoac Goodput chua dat tai yeu cau)
            bool congested = (delayMs[b] > targetDelayMs) ||
                             (offeredMbps[b] > 0.0 && goodput[b] < 0.92 * std::min(offeredMbps[b], 95.0));
            // Vi pham nhieu nghiem trong khi mat goi cao ma khong dang nghen doi kenh
            bool severeInterference = (!congested && estLossPct[b] >= 5.0);

            if (severeInterference)
            {
                st.consecutiveViolation++;
                st.consecutiveGood = 0;
            }
            else if (congested)
            {
                st.consecutiveGood++;
                st.consecutiveViolation = 0;
            }
            else
            {
                st.consecutiveGood = 0;
                st.consecutiveViolation = 0;
            }

            // Truong hop 1: Quan sat 2 cua so sau dieu chinh & Rollback neu lam xau QoS
            if (st.pendingEval)
            {
                st.evalWindowsCount++;
                st.evalGoodputSum += goodput[b];
                st.evalDelaySum += delayMs[b];
                st.evalLossSum += estLossPct[b];
                st.evalNeighborGoodputSum += goodput[nb];
                st.evalNeighborDelaySum += delayMs[nb];

                if (st.evalWindowsCount < evalWindows)
                {
                    action = "OBSERVE";
                    reason = "POST_ADJUST_WINDOW_" + std::to_string(st.evalWindowsCount);
                    evalStatus = "PENDING";
                }
                else
                {
                    double avgGp = st.evalGoodputSum / evalWindows;
                    double avgDelay = st.evalDelaySum / evalWindows;
                    double avgNbGp = st.evalNeighborGoodputSum / evalWindows;

                    bool shouldRollback = false;
                    std::string rbReason = "";

                    if (st.lastAction == "INCREASE")
                    {
                        bool gpNotImproved = (avgGp <= st.preGoodput * 1.005);
                        bool selfWorse = (st.preGoodput > 0.5 && avgGp < st.preGoodput * 0.98) ||
                                         (gpNotImproved && avgDelay > st.preDelayMs * 1.15);
                        bool neighborWorse = (st.preNeighborGoodput > 0.5 && avgNbGp < st.preNeighborGoodput * 0.95);
                        if (selfWorse || neighborWorse)
                        {
                            shouldRollback = true;
                            rbReason = selfWorse ? "SELF_QOS_DEGRADED" : "NEIGHBOR_QOS_DEGRADED";
                        }
                    }

                    if (shouldRollback)
                    {
                        newLevel = st.prevObssPd;
                        SetObssPdLevelForDevices(targetDevices, newLevel);
                        st.currentObssPd = newLevel;
                        st.safeMaxObssPd = newLevel;
                        action = "ROLLBACK";
                        reason = rbReason;
                        evalStatus = "ROLLED_BACK";
                        st.consecutiveGood = 0;
                        st.consecutiveViolation = 0;
                    }
                    else
                    {
                        action = "KEEP";
                        reason = "QOS_VERIFIED";
                        evalStatus = "KEPT";
                    }

                    st.pendingEval = false;
                    st.evalWindowsCount = 0;
                    anyPendingEval = bssStates[0].pendingEval || bssStates[1].pendingEval;
                }
            }
            // Truong hop 2: Dieu chinh luan phien tung BSS sau 2 cua so xac nhan
            else
            {
                double effectiveMax = std::min(maxObssPd, st.safeMaxObssPd);
                if (st.consecutiveViolation >= confirmWindows && st.currentObssPd > minObssPd)
                {
                    if (!anyPendingEval && !adjustmentMadeThisWindow)
                    {
                        newLevel = std::max(minObssPd, st.currentObssPd - stepDb);
                        if (newLevel != st.currentObssPd)
                        {
                            st.prevObssPd = st.currentObssPd;
                            st.currentObssPd = newLevel;
                            SetObssPdLevelForDevices(targetDevices, newLevel);

                            st.pendingEval = true;
                            st.evalWindowsCount = 0;
                            st.lastAction = "DECREASE";
                            st.preGoodput = goodput[b];
                            st.preDelayMs = delayMs[b];
                            st.preLossPct = estLossPct[b];
                            st.preNeighborGoodput = goodput[nb];
                            st.preNeighborDelayMs = delayMs[nb];
                            st.evalGoodputSum = 0.0;
                            st.evalDelaySum = 0.0;
                            st.evalLossSum = 0.0;
                            st.evalNeighborGoodputSum = 0.0;
                            st.evalNeighborDelaySum = 0.0;
                            st.consecutiveViolation = 0;

                            action = "DECREASE";
                            reason = "INTERFERENCE_2W";
                            evalStatus = "STARTED_EVAL";
                            anyPendingEval = true;
                            adjustmentMadeThisWindow = true;
                        }
                    }
                    else
                    {
                        action = "DEFER";
                        reason = "OTHER_BSS_EVALUATING";
                    }
                }
                else if (st.consecutiveGood >= confirmWindows && st.currentObssPd < effectiveMax)
                {
                    if (!anyPendingEval && !adjustmentMadeThisWindow)
                    {
                        newLevel = std::min(effectiveMax, st.currentObssPd + stepDb);
                        if (newLevel != st.currentObssPd)
                        {
                            st.prevObssPd = st.currentObssPd;
                            st.currentObssPd = newLevel;
                            SetObssPdLevelForDevices(targetDevices, newLevel);

                            st.pendingEval = true;
                            st.evalWindowsCount = 0;
                            st.lastAction = "INCREASE";
                            st.preGoodput = goodput[b];
                            st.preDelayMs = delayMs[b];
                            st.preLossPct = estLossPct[b];
                            st.preNeighborGoodput = goodput[nb];
                            st.preNeighborDelayMs = delayMs[nb];
                            st.evalGoodputSum = 0.0;
                            st.evalDelaySum = 0.0;
                            st.evalLossSum = 0.0;
                            st.evalNeighborGoodputSum = 0.0;
                            st.evalNeighborDelaySum = 0.0;
                            st.consecutiveGood = 0;

                            action = "INCREASE";
                            reason = "CONGESTION_EXPLORE_SR_2W";
                            evalStatus = "STARTED_EVAL";
                            anyPendingEval = true;
                            adjustmentMadeThisWindow = true;
                        }
                    }
                    else
                    {
                        action = "DEFER";
                        reason = "OTHER_BSS_EVALUATING";
                    }
                }
                else
                {
                    action = "HOLD";
                    reason = (st.currentObssPd >= effectiveMax) ? "AT_SAFE_CEILING" : (congested ? "WAIT_CONFIRM_CONGESTION" : "STABLE_NO_CONGESTION");
                }
            }

            if (baseline4ControlFile.is_open())
            {
                baseline4ControlFile
                    << windowStart << "," << windowEnd << "," << (b + 1) << ","
                    << goodput[b] << "," << delayMs[b] << "," << estLossPct[b] << ","
                    << oldLevel << "," << newLevel << ","
                    << action << "," << reason << "," << evalStatus << "\n";
            }

            std::cout << "[Baseline 4][BSS" << (b + 1) << "] "
                      << "GP: " << goodput[b] << " Mbps, Delay: " << delayMs[b]
                      << " ms, Loss: " << estLossPct[b] << "% | OBSS/PD: "
                      << oldLevel << " -> " << newLevel << " dBm | "
                      << action << " (" << reason << ")" << std::endl;
        }
    }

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

    uint32_t bss1QueuePackets = ap1Queue->GetNPackets();
    uint32_t bss1QueueBytes = ap1Queue->GetNBytes();
    uint32_t bss2QueuePackets = ap2Queue->GetNPackets();
    uint32_t bss2QueueBytes = ap2Queue->GetNBytes();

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
              << bss1QueuePackets << "," << bss1QueueBytes << ","
              << bss2QueuePackets << "," << bss2QueueBytes << ","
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

    if (windowEnd < 16.0)
    {
        Simulator::Schedule(
            Seconds(windowStart >= 15.0 ? 1.001 : 1.0),
            &RecordQosWindow,
            serverApps, monitor, classifier,
            currentReceived, currentFlowRx, currentDelayNs,
            windowEnd, baseline3, adaptiveDevices, currentObssPd,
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
    baseline4ControlFile.open("baseline4-control.csv");
    NS_ABORT_MSG_IF(!baseline4ControlFile.is_open(),
                    "Cannot open baseline4-control.csv");

    baseline4ControlFile
        << "Window_start_s,Window_end_s,BSS,"
        << "Goodput_Mbps,Mean_delay_ms,Est_loss_percent,"
        << "Old_OBSS_PD_dBm,New_OBSS_PD_dBm,"
        << "Action,Reason,Eval_status\n";
}

double offeredLoad1Mbps = 24.576 / interval1;
double offeredLoad2Mbps = 24.576 / interval2;

Simulator::Schedule(
    Seconds(2.0),
    &RecordQosWindow,
    serverApps,
    monitor,
    classifier,
    initialReceived,
    initialFlowRx,
    initialDelayNs,
    1.0,
    baseline3,
    adaptiveDevices,
    obssPd,
    baseline4,
    bss1AdaptiveDevices,
    bss2AdaptiveDevices,
    initialBssStates,
    offeredLoad1Mbps,
    offeredLoad2Mbps,
    apDevices1.Get(0),
    apDevices2.Get(0));

// M2: Reset MAC counters at 1s so the first window covers 1-2s.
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
            received * 1024.0 * 8.0 / 9.0 / 1e6;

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
        totalReceived * 1024.0 * 8.0 / 9.0 / 1e6;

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
