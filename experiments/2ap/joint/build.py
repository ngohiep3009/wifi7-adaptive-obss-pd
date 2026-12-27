from pathlib import Path
import json, subprocess, shlex, hashlib
root=Path.home()/'wifi7-research'
ns=root/'ns-3-dev'
cache=ns/'cmake-cache'
src=ns/'scratch/wifi7-shift-r3.cc'
versions=json.loads((root/'results/report-r3-32/versions.json').read_text())
for f in [src,root/'wifi7_report32.py']:
    assert hashlib.sha256(f.read_bytes()).hexdigest()==versions[f.name]
s=src.read_text()
s=s.replace('using namespace ns3;', 'using namespace ns3;\n#include "joint.h"').replace('"ns3::ConstantObssPdAlgorithm"', '"ns3::ObservedPd"')
i=s.index('    if (baseline4 && windowStart')
j=s.index('    // M2: Snapshot', i)
s=s[:i]+'''    if (baseline4 && windowEnd < simDuration)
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

'''+s[j:]
Path('wifi7-joint.cc').write_text(s)
unit=next(x for x in json.loads((cache/'compile_commands.json').read_text()) if x['file'].endswith('/wifi7-shift-r3.cc'))
args=shlex.split(unit['command'])
args=args[args.index('/usr/bin/c++'):args.index('-o')]
subprocess.run(args+['-g0','-c','wifi7-joint.cc','-o','joint.o'],check=True)
line=subprocess.check_output(['ninja','-C',str(cache),'-t','commands','scratch_wifi7-shift-r3'],text=True).splitlines()[-1]
args=shlex.split(line)[2:]
args[args.index('-o')-1]='joint.o'
args[args.index('-o')+1]='joint'
subprocess.run(args[:args.index('&&')],check=True)
