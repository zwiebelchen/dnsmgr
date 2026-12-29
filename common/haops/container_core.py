"""Rootful local containers and restricted managed Docker Compose projects."""
import ipaddress,json,re,shutil,tempfile
from pathlib import Path
from hostops import Error,run,output,installed,version,unit,apt_preview,apt_apply,digest,root_dir,trusted_file,write_new,atomic_replace
ROOT=Path("/var/lib/ice2k/compose")
GROUPS={"docker":["docker.io","docker-compose"],"podman":["podman"],"podman-compose":["podman","podman-compose"]}
def engine(e):
    if e=="docker":return ["/usr/bin/docker","--host","unix:///var/run/docker.sock"]
    if e=="podman":return ["/usr/bin/podman","--remote=false"]
    raise Error("Unknown engine.")
def cmd(e,*a,**kw):return run(engine(e)+list(a),**kw)
def require(e):
    if not Path(engine(e)[0]).is_file():raise Error("Install selected local engine first.")
def status():
    result={}
    for e,pkg in (("docker","docker.io"),("podman","podman")):
        present=Path(engine(e)[0]).is_file()
        ready=present and cmd(e,"info",check=False,timeout=20).returncode==0
        result[e]={"installed":present,"package":version(pkg),"ready":ready,"service":unit("docker") if e=="docker" else "daemonless/rootful",
                   "compose":present and cmd(e,"compose","version",check=False,timeout=15).returncode==0 if e=="docker" else installed("podman-compose")}
    return result
def package_plan(d):
    g=d["group"]
    if g not in GROUPS:raise Error("Unknown package group.")
    _,p,h=apt_preview(GROUPS[g]);return {"plan":p,"hash":h,"group":g}
def package_apply(d):
    g=d["group"]
    if g not in GROUPS or d.get("confirm")!=g or d.get("maintenance") is not True:raise Error("Confirm reviewed exact package plan and maintenance window.")
    apt_apply(GROUPS[g],None,d["hash"]);return status()
def docker_start(d):
    require("docker")
    if d.get("confirm")!="docker":raise Error("Type docker to start the local service.")
    run(["systemctl","start","docker.service"],timeout=120);return status()
def rows(raw):
    t=raw.strip()
    if not t:return []
    try:v=json.loads(t)
    except ValueError:v=[json.loads(line) for line in t.splitlines() if line.strip()]
    if isinstance(v,dict):v=[v]
    if not isinstance(v,list) or not all(isinstance(x,dict) for x in v):raise Error("Engine output unrecognized.")
    return v
def container_list(e):
    require(e)
    a=["ps","-a","--no-trunc","--format","{{json .}}" if e=="docker" else "json"]
    result=[]
    for r in rows(cmd(e,*a).stdout):
        i=str(r.get("ID") or r.get("Id") or r.get("id") or "")
        if not re.fullmatch(r"[a-f0-9]{12,64}",i):raise Error("Invalid engine container ID.")
        n=r.get("Names") or r.get("Name") or i
        result.append({"engine":e,"id":i,"name":", ".join(n) if isinstance(n,list) else str(n),
          "image":str(r.get("Image") or r.get("ImageName") or ""),"state":str(r.get("State") or "").lower(),
          "status":str(r.get("Status") or ""),"ports":r.get("Ports") or ""})
    return result
def image_list(e):
    require(e)
    p=cmd(e,"image","ls","--no-trunc","--format","{{json .}}" if e=="docker" else "json")
    out=[]
    for r in rows(p.stdout):
        names=r.get("Names") or [str(r.get("Repository") or "<none>")+":"+str(r.get("Tag") or "<none>")]
        if not isinstance(names,list):names=[str(names)]
        out.append({"id":str(r.get("ID") or r.get("Id") or ""),"names":names,"size":r.get("Size")})
    return out
def volumes(e):
    require(e)
    p=cmd(e,"volume","ls","--format","{{json .}}" if e=="docker" else "json")
    return [{"name":r.get("Name"),"driver":r.get("Driver")} for r in rows(p.stdout)]
def networks(e):
    require(e)
    p=cmd(e,"network","ls","--format","{{json .}}" if e=="docker" else "json")
    return [{"name":r.get("Name") or r.get("name"),"driver":r.get("Driver") or r.get("driver")} for r in rows(p.stdout)]
def name(v):
    if not isinstance(v,str) or not re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_.-]{0,62}",v):raise Error("Use a simple name.")
    return v
def project_name(v):
    if not isinstance(v,str) or not re.fullmatch(r"[a-z0-9][a-z0-9_-]{0,47}",v):raise Error("Project/service name: lowercase letters, digits, underscore or hyphen.")
    return v
def image_ref(s):
    if not isinstance(s,str) or len(s)>250 or not re.fullmatch(r"[a-z0-9.-]+(?::[0-9]{1,5})?/[a-z0-9][a-z0-9._/-]*(?::[A-Za-z0-9_][A-Za-z0-9_.-]{0,127}|@sha256:[a-f0-9]{64})?",s):
        raise Error("Use a fully qualified OCI image (for example docker.io/library/nginx:stable).")
    repo=s.split("@")[0].split("/")
    if not ("." in repo[0] or ":" in repo[0] or repo[0]=="localhost") or any(x in (".","..","") for x in repo):raise Error("Explicit registry required.")
    return s
def image_pull(d):
    e=d["engine"];require(e);ref=image_ref(d["image"])
    if d.get("confirm")!=ref:raise Error("Type exact verified image reference.")
    cmd(e,"pull",ref,timeout=900);return image_list(e)
def container_action(d):
    e=d["engine"];require(e);i=d["id"]
    if not isinstance(i,str) or not re.fullmatch(r"[a-f0-9]{12,64}",i):raise Error("Invalid container ID.")
    r=next((x for x in container_list(e) if x["id"]==i),None)
    if not r:raise Error("Container disappeared; refresh.")
    a=d["operation"]
    if a=="logs":
        p=cmd(e,"logs","--tail","100",i,timeout=30)
        return {"logs":(p.stdout+"\n"+p.stderr)[-60000:]}
    if d.get("confirm")!=r["name"] or a not in ("start","stop","restart","rm"):raise Error("Type exact container name.")
    if a=="rm" and r["state"] not in ("exited","created","stopped","configured"):raise Error("Remove only stopped containers; no force or volume removal.")
    cmd(e,a,i,timeout=180);return container_list(e)
def resource_create(d):
    e=d["engine"];require(e);n=name(d["name"]);kind=d["kind"]
    if d.get("confirm")!=n or kind not in ("volume","network"):raise Error("Type exact name.")
    if any(x["name"]==n for x in (volumes(e) if kind=="volume" else networks(e))):raise Error("Name already exists.")
    cmd(e,kind,"create",* (["--driver","local"] if kind=="volume" else ["--driver","bridge"]),n)
    return volumes(e) if kind=="volume" else networks(e)
def local_volume(e,n):
    n=name(n);r=rows(cmd(e,"volume","inspect",n).stdout)
    if len(r)!=1 or r[0].get("Name")!=n or r[0].get("Driver")!="local" or r[0].get("Options") not in (None,{}):
        raise Error("Use an existing ordinary local named volume, not host-bind/plugin volume.")
    return n
def port_spec(d,check=True):
    host=d.get("host_ip","").strip(); hp=d.get("host_port","");cp=d.get("container_port","")
    if not hp and not cp:return None
    if not str(hp).isdigit() or not str(cp).isdigit() or not 1<=int(hp)<=65535 or not 1<=int(cp)<=65535:raise Error("Ports 1–65535.")
    try:a=ipaddress.IPv4Address(host or "127.0.0.1")
    except ValueError as exc:raise Error("Use explicit IPv4 bind address.") from exc
    if a.is_unspecified or a.is_multicast or a.is_link_local or a.is_reserved:raise Error("No wildcard or invalid listen address.")
    if not a.is_loopback and check:
        local={x["local"] for i in json.loads(run(["ip","-j","address"]).stdout) for x in i.get("addr_info",[]) if x.get("family")=="inet"}
        if str(a) not in local or d.get("expose") is not True:raise Error("Confirm LAN exposure and choose an actual local address.")
    proto=d.get("protocol","tcp")
    if proto not in ("tcp","udp"):raise Error("Use TCP or UDP.")
    return f"{a}:{int(hp)}:{int(cp)}/{proto}"
def service(d,e,check=True):
    image=image_ref(d["image"]);n=name(d["name"])
    p=port_spec(d,check)
    volume=d.get("volume","").strip();target=d.get("target","").strip()
    if bool(volume)!=bool(target):raise Error("Volume and container path required together.")
    if volume:
        name(volume)
        if not re.fullmatch(r"/[A-Za-z0-9_./-]+",target) or any(t in (".","..") for t in target.split("/")) or "//" in target:raise Error("Use a simple absolute path inside container.")
        if check:local_volume(e,volume)
    restart=d.get("restart","no")
    if restart not in ("no","unless-stopped","on-failure"):raise Error("Unknown restart policy.")
    return {"name":n,"image":image,"port":p,"volume":volume,"target":target,"restart":restart}
def run_plan(d):
    e=d["engine"];require(e);s=service(d,e)
    if any(r["name"]==s["name"] for r in container_list(e)):raise Error("Container name already exists.")
    # Resolve exact local image ID; never pull or run a newly retagged image.
    img=cmd(e,"image","inspect","--format","{{.Id}}",s["image"]).stdout.strip()
    if not re.fullmatch(r"(?:sha256:)?[a-f0-9]{64}",img):raise Error("Local image ID unavailable.")
    a=engine(e)+["run","--detach","--pull=never","--name",s["name"],"--security-opt","no-new-privileges","--restart",s["restart"]]
    if s["port"]:a+=["--publish",s["port"]]
    if s["volume"]:a+=["--mount","type=volume,source="+s["volume"]+",target="+s["target"]]
    a+=[img]
    return {"args":a,"hash":digest(json.dumps(a)),"name":s["name"]}
def run_apply(d):
    p=run_plan(d)
    if d.get("confirm")!=p["name"] or p["hash"]!=d.get("hash"):raise Error("Run plan changed or confirmation missing.")
    run(p["args"],timeout=180);return container_list(d["engine"])
def compose_args(n,path):
    return engine("docker")+["compose","--project-name",n,"--project-directory",str(path.parent),"--env-file","/dev/null","--file",str(path)]
def compose_list():
    require("docker")
    return rows(cmd("docker","compose","ls","--all","--format","json").stdout)
def render_project(spec):
    result={"services":{},"volumes":{}}
    for s in spec:
        n=project_name(s["name"])
        if n in result["services"]:raise Error("Duplicate service name.")
        if set(s)!={"name","image","port","volume","target","restart"}:raise Error("Unsupported service fields.")
        image_ref(s["image"]);v={"image":s["image"],"pull_policy":"never","restart":s["restart"],"security_opt":["no-new-privileges"]}
        if s["restart"] not in ("no","unless-stopped","on-failure"):raise Error("Invalid restart policy.")
        if s["port"]:
            parts=re.fullmatch(r"([0-9.]+):(\d+):(\d+)/(tcp|udp)",s["port"])
            if not parts or port_spec(dict(zip(("host_ip","host_port","container_port","protocol"),parts.groups())),False)!=s["port"]:raise Error("Invalid stored port.")
            v["ports"]=[s["port"]]
        if s["volume"]:
            name(s["volume"])
            if not re.fullmatch(r"/[A-Za-z0-9_./-]+",s["target"]) or any(t in (".","..") for t in s["target"].split("/")):raise Error("Invalid stored volume target.")
            v["volumes"]=[{"type":"volume","source":s["volume"],"target":s["target"]}]
            result["volumes"][s["volume"]]={"external":True,"name":s["volume"]}
        result["services"][n]=v
    return json.dumps(result,indent=2)+"\n"
def manifest(n):
    n=project_name(n);f=ROOT/n/"compose.json"
    trusted_file(f)
    # Only files generated by this worker may be launched, validate shape
    # by rebuilding the exact canonical configuration from service metadata.
    r=ROOT/n/"services.json";trusted_file(r)
    spec=json.loads(r.read_text())
    if not isinstance(spec,list) or not 1<=len(spec)<=32 or render_project(spec)!=f.read_text():raise Error("Project files changed or inconsistent; no automatic execution.")
    return f,spec
def project_inventory():
    result=[]
    if ROOT.is_dir():
        for d in sorted(ROOT.iterdir()):
            try:
                f,s=manifest(d.name);result.append({"project":d.name,"services":[x["name"] for x in s],"valid":True})
            except (Error,OSError,ValueError,TypeError):
                result.append({"project":d.name,"services":[],"valid":False})
    return result
def project_plan(d):
    require("docker");n=project_name(d["project"]);s=service(d,"docker");project_name(s["name"])
    folder=ROOT/n;f=folder/"compose.json";r=folder/"services.json"
    existing=folder.exists() or folder.is_symlink()
    if existing:
        f,old=manifest(n)
        if cmd("docker","ps","-a","--filter","label=com.docker.compose.project="+n,"--format","{{.ID}}").stdout.strip():raise Error("Bring managed project down before adding services (keeps volumes).")
        previous=digest(f.read_text())
    else:
        if any(x.get("Name")==n for x in compose_list()):raise Error("An unmanaged project already uses this name.")
        old=[];previous=None
    spec=old+[s]
    if len(spec)>32:raise Error("Maximum 32 services.")
    rendered=render_project(spec)
    return {"project":n,"spec":spec,"config":rendered,"previous":previous,"hash":digest(json.dumps([n,previous,rendered]))}
def project_apply(d):
    p=project_plan(d);n=p["project"]
    if d.get("confirm")!=n or d.get("hash")!=p["hash"]:raise Error("Project preview changed or confirmation missing.")
    # Compose's own schema validation prior to file writes.
    with tempfile.TemporaryDirectory() as t:
        temp=Path(t)/"compose.json";temp.write_text(p["config"])
        run(compose_args(n,temp)+["config","--quiet"])
    f=ROOT/n/"compose.json";r=ROOT/n/"services.json"
    spec=json.dumps(p["spec"],indent=2)+"\n"
    if p["previous"] is None:
        root_dir(f.parent);write_new(f,p["config"],0o600);write_new(r,spec,0o600)
    else:
        # If interrupted between writes, manifest rejects the mismatch.
        atomic_replace(f,p["config"],p["previous"]);atomic_replace(r,spec,digest(r.read_text()))
    return project_inventory()
def project_owned(n,f,s):
    # Compose project names are global to this daemon. Refuse external projects
    # sharing a name; otherwise down/stop could touch unrelated containers.
    ids=cmd("docker","ps","-a","--no-trunc","--filter","label=com.docker.compose.project="+n,"--format","{{.ID}}").stdout.split()
    services={v["name"] for v in s}
    for i in ids:
        if not re.fullmatch(r"[a-f0-9]{64}",i):raise Error("Unexpected container ID.")
        labels=json.loads(cmd("docker","inspect","--format","{{json .Config.Labels}}",i).stdout)
        if not isinstance(labels,dict) or labels.get("com.docker.compose.project.config_files")!=str(f) or labels.get("com.docker.compose.project.working_dir")!=str(f.parent) or labels.get("com.docker.compose.service") not in services:
            raise Error("Foreign containers use this Compose project name; operation blocked.")
def project_action(d):
    require("docker");n=project_name(d["project"]);f,s=manifest(n);a=d["operation"]
    if d.get("confirm")!=n or a not in ("up","stop","down"):raise Error("Type project name.")
    project_owned(n,f,s)
    if a=="up":
        for v in s:
            if v["volume"]:local_volume("docker",v["volume"])
            if v["port"]:
                match=re.fullmatch(r"([0-9.]+):(\d+):(\d+)/(tcp|udp)",v["port"])
                port_spec({**dict(zip(("host_ip","host_port","container_port","protocol"),match.groups())),"expose":True})
            cmd("docker","image","inspect","--format","{{.Id}}",v["image"])
        suffix=["up","--detach","--no-build","--pull","never","--no-recreate"]
    else:suffix=[a] # no volume deletion or force
    run(compose_args(n,f)+suffix,timeout=300);return compose_list()
