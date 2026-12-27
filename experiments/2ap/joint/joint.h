#include "ns3/constant-obss-pd-algorithm.h"
static std::vector<double> samples;
namespace ns3 {
class ObservedPd : public ConstantObssPdAlgorithm
{
  public:
    static TypeId GetTypeId()
    {
        static TypeId id = TypeId("ns3::ObservedPd").SetParent<ConstantObssPdAlgorithm>()
            .AddConstructor<ObservedPd>();
        return id;
    }
    void ReceiveHeSigA(HeSigAParameters p) override
    {
        auto own = m_device->GetHeConfiguration()->m_bssColor;
        if (own && p.bssColor && own != p.bssColor)
            samples.push_back(static_cast<double>(p.rssi));
        ConstantObssPdAlgorithm::ReceiveHeSigA(p);
    }
};
NS_OBJECT_ENSURE_REGISTERED(ObservedPd);
}
// Centralized controller for static BSSs. Calibrate at default power before
// changing either AP, so later power changes do not bias the RSSI class.
struct Controller
{
    using Pair = std::array<double, 2>;
    Pair pd{-82, -82};
    Pair power{16.0206, 16.0206};
    std::array<uint64_t, 2> lastTx{};
    double initialRssi = 0;
    int heavy = -1;
    int congested = 0;
    bool protectLight = false;
    std::ofstream trace{"control.csv"};

    Controller()
    {
        trace << "time,initial_rssi,load1,load2,gp1,gp2,delay1,delay2,q1,q2,pd1,pd2,ap1,ap2,mode\n";
    }

    void Update(double now, Pair goodput, Pair delay, Pair queue, std::array<uint64_t,2> tx)
    {
        if (initialRssi == 0 && samples.size() >= 4)
        {
            std::sort(samples.begin(), samples.end());
            initialRssi = samples[4 * samples.size() / 5];
        }
        samples.clear();
        Pair load;
        for (int i = 0; i < 2; ++i)
            load[i] = (tx[i] - lastTx[i]) * 8192.0 / 0.2e6;
        lastTx = tx;

        const char* mode = "calibrate";
        if (initialRssi != 0)
        {
            int high = load[0] >= load[1] ? 0 : 1;
            int low = 1 - high;
            bool skew = load[high] > 1.5 * load[low];
            bool pressure = queue[high] >= 0.05 || delay[high] > 5 ||
                            goodput[high] < 0.95 * load[high];
            if (!skew || heavy != high)
            {
                heavy = -1;
                congested = 0;
                protectLight = false;
            }
            if (skew && pressure)
                heavy = high;
            if (initialRssi >= -78)
            {
                mode = "strong_interference";
                power = {20,20};
                pd = {-82,-82};
            }
            else if (heavy == -1)
            {
                mode = "reuse";
                power = {13,13};
                pd = {-62,-62};
            }
            else
            {
                // Hold the choice until the offered load normalizes. Protect
                // the lighter BSS if its service falls behind for two windows.
                bool harm = queue[low] > 0.2 && delay[low] > 10 &&
                            goodput[low] < 0.9 * load[low];
                congested = harm ? congested + 1 : 0;
                if (congested >= 2)
                    protectLight = true;
                mode = protectLight ? "protect" : "asymmetric";
                power[high] = 20;
                power[low] = protectLight ? 20 : 13;
                pd = {-82,-82};
            }
        }
        trace << now << ',' << initialRssi;
        for (const auto& values : {load,goodput,delay,queue,pd,power})
            trace << ',' << values[0] << ',' << values[1];
        trace << ',' << mode << std::endl;
    }

    void ApplyPower(Ptr<WifiNetDevice> first, Ptr<WifiNetDevice> second) const
    {
        for (int i=0; i<2; ++i)
        {
            auto phy = (i == 0 ? first : second)->GetPhy();
            NS_ABORT_MSG_IF(phy->GetNTxPowerLevels() != 1, "Expected a single nominal power");
            phy->SetTxPowerStart(dBm_u{power[i]});
            phy->SetTxPowerEnd(dBm_u{power[i]});
            NS_ABORT_MSG_IF(phy->GetTxPowerStart()!=power[i] || phy->GetTxPowerEnd()!=power[i],
                            "Failed to apply AP power");
        }
    }
};
