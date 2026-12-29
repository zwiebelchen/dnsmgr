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
	std::cout<<"SAN inventory, protection and iSCSI command tests: OK\n";
}
