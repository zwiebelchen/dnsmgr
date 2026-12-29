#include "sancore.h"
#include <cassert>
#include <iostream>

static const std::string topology=R"({"blockdevices":[
{"name":"sda","kname":"sda","path":"/dev/sda","type":"disk","tran":"sata","size":1000},
{"name":"sdb","kname":"sdb","path":"/dev/sdb","type":"disk","size":1000,"children":[
{"name":"mpatha","kname":"dm-0","path":"/dev/mapper/mpatha","type":"mpath","size":1000,"children":[{"name":"mpatha1","kname":"dm-1","path":"/dev/mapper/mpatha1","type":"part","size":900}]}]},
{"name":"sdc","kname":"sdc","path":"/dev/sdc","type":"disk","tran":"fc","size":1000,"children":[
{"name":"mpatha","kname":"dm-0","path":"/dev/mapper/mpatha","type":"mpath","size":1000,"children":[{"name":"mpatha1","kname":"dm-1","path":"/dev/mapper/mpatha1","type":"part","size":900}]}]},
{"name":"sdd","kname":"sdd","path":"/dev/sdd","type":"disk","tran":"iscsi","size":1000}
]})";
static int mock(const std::vector<std::string>& args,std::string& out) {
	if(args[0]=="lsblk") {out=topology;return 0;}
	if(args[0]=="pvs") {out=R"({"report":[{"pv":[{"pv_name":"/dev/mapper/mpatha1","vg_name":"shared","pv_size":"1000","pv_free":"0"},{"pv_name":"/dev/sda","vg_name":"shared","pv_size":"1000","pv_free":"0"}]}]})";return 0;}
	if(args[0]=="readlink") {out=args.back()+"\n";return 0;}
	return 1;
}
static const std::string nvmeTopology=R"({"blockdevices":[
{"name":"nvme0n1","kname":"nvme0n1","path":"/dev/nvme0n1","type":"disk","tran":"nvme","size":1000},
{"name":"nvme1n1","kname":"nvme1n1","path":"/dev/nvme1n1","type":"disk","tran":"nvme","size":1000,"children":[{"name":"nvme1n1p1","kname":"nvme1n1p1","path":"/dev/nvme1n1p1","type":"part","size":500}]},
{"name":"nvme2n1","kname":"nvme2n1","path":"/dev/nvme2n1","type":"disk","tran":"nvme","size":1000},
{"name":"nvme3n1","kname":"nvme3n1","path":"/dev/nvme3n1","type":"disk","tran":"nvme","size":1000},
{"name":"nvme4n1","kname":"nvme4n1","path":"/dev/nvme4n1","type":"disk","tran":"nvme","size":1000}
]})";
static int nvmeMock(const std::vector<std::string>& a,std::string& o) {
    if(a[0]=="lsblk"){o=nvmeTopology;return 0;}
    if(a[0]=="cat") {
        if(a.back()=="/sys/class/block/nvme0n1/device/transport"){o="pcie\n";return 0;}
        if(a.back()=="/sys/class/block/nvme1n1/device/transport"){o="tcp\n";return 0;}
        if(a.back()=="/sys/class/nvme/nvme2/transport"){o="rdma\n";return 0;}
        if(a.back()=="/sys/class/nvme/nvme3/transport"){o="pcie\n";return 0;}
        return 1;
    }
    if(a[0]=="readlink"){
        if(a.back()=="/sys/class/block/nvme2n1"){o="/sys/devices/virtual/nvme-subsystem/nvme-subsys2/nvme2n1\n";return 0;}
        if(a.back()=="/sys/class/block/nvme3n1"){o="/sys/devices/virtual/nvme-subsystem/nvme-subsys3/nvme3n1\n";return 0;}
        o=a.back()+"\n";return 0;
    }
    if(a[0]=="ls"){
        if(a.back()=="/sys/class/nvme-subsystem/nvme-subsys2"){o="nvme2\nnvme2n1\n";return 0;}
        if(a.back()=="/sys/class/nvme-subsystem/nvme-subsys3"){o="nvme3\nnvme3n1\n";return 0;}
        return 1;
    }
    if(a[0]=="pvs"){o=R"({"report":[{"pv":[{"pv_name":"/dev/nvme1n1p1","vg_name":"nvmesan","pv_size":"500","pv_free":"0"}]}]})";return 0;}
    return 1;
}
int main() {
	auto d=disk::sanDevices(topology);
	assert(d.size()==5);
	auto protection=disk::sanProtection(mock);
	assert(protection.ok);
	for(auto v:{"/dev/sdb","/dev/sdc","/dev/sdd","/dev/dm-0","/dev/mapper/mpatha1","/dev/sda","/dev/shared/test","shared/test","shared"}) assert(disk::sanProtected(protection,v,mock));
	assert(!disk::sanProtected(protection,"/dev/nvme0n1",mock));
	assert(disk::collect(mock).disks.empty()); // shared VG plus its local PV are excluded
	auto maps=san::parseMaps("mpatha|3600123|dm-0|active|rw|9T|2|DELL,MD36xxf\n");
	assert(maps.size()==1 && maps[0].activePaths=="2");
	auto paths=san::parsePaths("3600123|sdb|1:0:0:1|active|ready|running|mpatha\n");
	assert(paths.size()==1 && paths[0].checker=="ready");
	auto targets=san::parseTargets("192.0.2.5:3260,1 iqn.2026-01.example:storage\n[2001:db8::1]:3260,2 iqn.2026-01.example:storage\ninvalid\n");
	assert(targets.size()==2);
	assert(!san::login(targets[0],"default").empty());
	assert(san::login(targets[0],"-bad").empty());
	auto sessions=san::parseSessions("tcp: [7] 192.0.2.5:3260,1 iqn.2026-01.example:storage (non-flash)\n");
	assert(sessions.size()==1 && sessions[0].id=="7" && !san::rescan(sessions[0]).empty());
	for(auto invalid:{"-x","192.0.2.5:0","a:65536","a;echo","[invalid]:3260","host:","host/path","[2001:db8::1]:bad"}) assert(san::discovery(invalid).empty());
	assert(!san::discovery("storage.local:3260").empty());
	assert(!san::discovery("[2001:db8::1]").empty());
    auto nvme=disk::sanProtection(nvmeMock);
    assert(nvme.ok);
    assert(!disk::sanProtected(nvme,"/dev/nvme0n1",nvmeMock));
    assert(!disk::sanProtected(nvme,"/dev/nvme3n1",nvmeMock));
    for(auto v:{"/dev/nvme1n1","/dev/nvme1n1p1","/dev/nvme2n1","/dev/nvme4n1","/dev/nvmesan/lv","nvmesan"})assert(disk::sanProtected(nvme,v,nvmeMock));
    auto ds=disk::sanDevices(nvmeTopology,nvmeMock);
    assert(ds.size()==4); // tcp disk + partition, rdma head, unknown disk
    auto nt=disk::parseNvmeDiscovery(R"({"records":[{"trtype":"tcp","traddr":"192.0.2.5","trsvcid":"4420","subnqn":"nqn.2026-01.example:storage","subtype":"nvme subsystem","treq":"not specified","tcp_sectype":"none"},{"trtype":"rdma","traddr":"2001:db8::1","trsvcid":"4420","subnqn":"nqn.2026-01.example:storage","subtype":"nvme subsystem","treq":"required"}]})");
    assert(nt.size()==2);
    assert(!san::nvmeDiscover("tcp","192.0.2.5","4420","").empty());
    assert(!san::nvmeDiscover("rdma","2001:db8::1","4420","2001:db8::2").empty());
    assert(san::nvmeDiscover("tcp","0.0.0.0","4420","").empty());
    assert(san::nvmeDiscover("tcp","--foo","4420","").empty());
    assert(san::nvmeDiscover("fc","192.0.2.5","4420","").empty());
    assert(san::nvmeDiscover("tcp","192.0.2.5","65536","").empty());
    auto nc=san::nvmeConnect(nt[0],"192.0.2.6");
    assert(!nc.empty()&&std::find(nc.begin(),nc.end(),"connect-all")==nc.end()&&std::find(nc.begin(),nc.end(),"--config=none")!=nc.end());
    assert(san::nvmeConnect(nt[1],"").empty());
    auto secure=nt[0];secure.sectype="tls1.3";assert(san::nvmeConnect(secure,"").empty());
    auto np=disk::parseNvmePaths(R"({"Subsystems":[{"Name":"nvme-subsys0","NQN":"nqn.2026-01.example:storage"},{"Paths":[{"Name":"nvme1","Transport":"tcp","Address":"traddr=192.0.2.5,trsvcid=4420","State":"live","ANAState":"optimized"}]}]})");
    assert(np.size()==1&&np[0].subsystem=="nvme-subsys0"&&np[0].ana=="optimized");
    auto np2=disk::parseNvmePaths(R"([{"HostNQN":"host","Subsystems":[{"Name":"nvme-subsys1","NQN":"nqn.2026-01.example:other","Paths":[{"Name":"nvme2","Transport":"fc","Address":"nn-0x11:pn-0x12","State":"live"}]}]}])");
    assert(np2.size()==1&&np2[0].transport=="fc"&&np2[0].subsystem=="nvme-subsys1");
	std::cout<<"SAN inventory, protection and iSCSI command tests: OK\n";
}
