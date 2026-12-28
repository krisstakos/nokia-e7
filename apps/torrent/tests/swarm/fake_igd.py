#!/usr/bin/env python3
"""A minimal UPnP Internet Gateway Device for testing: answers SSDP M-SEARCH,
serves a device description and a WANIPConnection:1 SOAP control endpoint.
Mappings are kept in memory and printed. MODE=refuse answers every
AddPortMapping with error 718; MODE=permanent rejects leases (725)."""
import os, re, socket, struct, threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

MODE = os.environ.get("MODE", "ok")
HOST = socket.gethostbyname(socket.gethostname())
PORT = 5000
SVC = "urn:schemas-upnp-org:service:WANIPConnection:1"
mappings = {}

DESC = f"""<?xml version="1.0"?>
<root xmlns="urn:schemas-upnp-org:device-1-0"><specVersion><major>1</major><minor>0</minor></specVersion>
<device><deviceType>urn:schemas-upnp-org:device:InternetGatewayDevice:1</deviceType><friendlyName>Test Router</friendlyName>
<deviceList><device><deviceType>urn:schemas-upnp-org:device:WANDevice:1</deviceType>
<deviceList><device><deviceType>urn:schemas-upnp-org:device:WANConnectionDevice:1</deviceType>
<serviceList>
<service><serviceType>urn:schemas-upnp-org:service:WANCommonInterfaceConfig:1</serviceType><controlURL>/ctl/CmnIfCfg</controlURL></service>
<service><serviceType>{SVC}</serviceType><serviceId>urn:upnp-org:serviceId:WANIPConn1</serviceId><controlURL>/ctl/IPConn</controlURL><SCPDURL>/WANIPCn.xml</SCPDURL></service>
</serviceList></device></deviceList></device></deviceList></device></root>"""

def envelope(inner):
    return ('<?xml version="1.0"?><s:Envelope xmlns:s="http://schemas.xmlsoap.org/soap/envelope/" '
            's:encodingStyle="http://schemas.xmlsoap.org/soap/encoding/"><s:Body>' + inner + '</s:Body></s:Envelope>')

def fault(code, desc):
    return envelope('<s:Fault><faultcode>s:Client</faultcode><faultstring>UPnPError</faultstring><detail>'
                    '<UPnPError xmlns="urn:schemas-upnp-org:control-1-0"><errorCode>%d</errorCode>'
                    '<errorDescription>%s</errorDescription></UPnPError></detail></s:Fault>' % (code, desc))

def arg(body, name):
    m = re.search(r"<%s>([^<]*)</%s>" % (name, name), body)
    return m.group(1) if m else ""

class H(BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def reply(self, code, body):
        b = body.encode()
        self.send_response(code)
        self.send_header("Content-Type", 'text/xml; charset="utf-8"')
        self.send_header("Content-Length", str(len(b)))
        self.end_headers()
        self.wfile.write(b)
    def do_GET(self):
        print("GET", self.path, flush=True)
        self.reply(200, DESC) if self.path == "/rootDesc.xml" else self.reply(404, "")
    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length", 0))).decode()
        action = self.headers.get("SOAPAction", "").strip('"').split("#")[-1]
        if self.path != "/ctl/IPConn":
            return self.reply(404, "")
        if action == "AddPortMapping":
            key = (arg(body, "NewProtocol"), arg(body, "NewExternalPort"))
            lease = arg(body, "NewLeaseDuration")
            if MODE == "refuse":
                print("AddPortMapping", key, "-> 718", flush=True)
                return self.reply(500, fault(718, "ConflictInMappingEntry"))
            if MODE == "permanent" and lease != "0":
                print("AddPortMapping", key, "lease", lease, "-> 725", flush=True)
                return self.reply(500, fault(725, "OnlyPermanentLeasesSupported"))
            mappings[key] = (arg(body, "NewInternalClient"), arg(body, "NewInternalPort"), lease,
                             arg(body, "NewPortMappingDescription"))
            print("AddPortMapping", key, "->", mappings[key], flush=True)
            return self.reply(200, envelope('<u:AddPortMappingResponse xmlns:u="%s"/>' % SVC))
        if action == "DeletePortMapping":
            key = (arg(body, "NewProtocol"), arg(body, "NewExternalPort"))
            print("DeletePortMapping", key, "found" if mappings.pop(key, None) else "missing", flush=True)
            return self.reply(200, envelope('<u:DeletePortMappingResponse xmlns:u="%s"/>' % SVC))
        if action == "GetExternalIPAddress":
            print("GetExternalIPAddress", flush=True)
            return self.reply(200, envelope('<u:GetExternalIPAddressResponse xmlns:u="%s">'
                                            '<NewExternalIPAddress>203.0.113.7</NewExternalIPAddress>'
                                            '</u:GetExternalIPAddressResponse>' % SVC))
        self.reply(500, fault(401, "Invalid Action"))

def ssdp():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM, socket.IPPROTO_UDP)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(("", 1900))
    s.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP,
                 struct.pack("4s4s", socket.inet_aton("239.255.255.250"), socket.inet_aton(HOST)))
    while True:
        data, addr = s.recvfrom(2048)
        if not data.startswith(b"M-SEARCH"):
            continue
        st = re.search(rb"^ST:\s*(\S+)", data, re.I | re.M)
        st = st.group(1).decode() if st else ""
        if "InternetGatewayDevice:1" not in st and st != SVC and st != "ssdp:all":
            continue
        print("M-SEARCH from", addr, st, flush=True)
        reply = ("HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age=120\r\nST: %s\r\nUSN: uuid:test::%s\r\n"
                 "EXT:\r\nSERVER: Linux UPnP/1.1 test/1.0\r\nLOCATION: http://%s:%d/rootDesc.xml\r\n\r\n"
                 % (st, st, HOST, PORT))
        s.sendto(reply.encode(), addr)

threading.Thread(target=ssdp, daemon=True).start()
print("fake IGD on", HOST, "mode", MODE, flush=True)
ThreadingHTTPServer(("", PORT), H).serve_forever()
