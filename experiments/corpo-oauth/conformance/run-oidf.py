from pathlib import Path
import subprocess,tempfile,os,time,ssl,urllib.request,json
from xml.etree import ElementTree as E
root=Path(__file__).resolve().parent.parent;tools=root.parent/'tools'
jar=Path(os.environ.get('OIDF_SUITE_JAR',str(tools/'oidf/conformance-suite-master/target/fapi-test-suite.jar')))
mongod=Path(os.environ.get('MONGOD_BIN',str(tools/'mongodb-linux-x86_64-ubuntu2204-6.0.13/bin/mongod')))
if not jar.exists() or not mongod.exists():
 print('Official OIDF test infrastructure is missing: configure OIDF_SUITE_JAR and MONGOD_BIN.',flush=True);raise SystemExit(77)
processes=[]
with tempfile.TemporaryDirectory(prefix='corpo-oidf-') as directory:
 path=Path(directory);(path/'db').mkdir();logs=[]
 def run(args,**kw):return subprocess.run(args,check=True,cwd=root,**kw)
 def start(args,name,env=None,cwd=None):
  log=open(path/(name+'.log'),'w');logs.append(log);p=subprocess.Popen(args,cwd=cwd or root,env=env,stdout=log,stderr=subprocess.STDOUT);processes.append(p);return p
 try:
  run(['openssl','req','-x509','-newkey','rsa:2048','-nodes','-keyout',str(path/'key.pem'),'-out',str(path/'cert.pem'),'-days','2','-subj','/CN=127.0.0.1','-addext','subjectAltName=IP:127.0.0.1,DNS:localhost'],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
  run(['openssl','pkcs12','-export','-out',str(path/'server.p12'),'-inkey',str(path/'key.pem'),'-in',str(path/'cert.pem'),'-passout','pass:local-conformance-only'],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
  run(['keytool','-importcert','-noprompt','-alias','corpo-local','-file',str(path/'cert.pem'),'-keystore',str(path/'trust.p12'),'-storepass','local-conformance-only'],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
  start([str(mongod),'--dbpath',str(path/'db'),'--bind_ip','127.0.0.1','--port','27017','--nounixsocket'],'mongo')
  start(['java','-Djavax.net.ssl.trustStore='+str(path/'trust.p12'),'-Djavax.net.ssl.trustStorePassword=local-conformance-only','-jar',str(jar),'--server.address=127.0.0.1','--server.port=8443','--server.ssl.enabled=true','--server.ssl.key-store='+str(path/'server.p12'),'--server.ssl.key-store-password=local-conformance-only','--server.ssl.key-store-type=PKCS12','--spring.mongodb.uri=mongodb://127.0.0.1:27017/test_suite','--fintechlabs.devmode=true','--fintechlabs.startredir=false','--fintechlabs.base_url=https://127.0.0.1:8443'],'suite')
  ctx=ssl.create_default_context(cafile=str(path/'cert.pem'));base='https://127.0.0.1:8443'
  for n in range(60):
   try:
    with urllib.request.urlopen(base+'/api/runner/available',context=ctx,timeout=1) as r:available=json.load(r)
    break
   except Exception:time.sleep(1)
  else:raise RuntimeError('Official suite did not become ready')
  module='oidcc-ensure-request-with-valid-pkce-succeeds';assert any(m['testName']==module for m in available)
  cases=E.parse(root/'scenarios/oidf.xml').getroot().findall('{urn:corpo:tests}case');failed=False;completed=0
  if os.environ.get('OIDF_INCLUDE_PENDING')!='1':cases=[c for c in cases if c.get('gate','automated')=='automated']
  if os.environ.get('OIDF_CASE_FILTER'):cases=[c for c in cases if os.environ['OIDF_CASE_FILTER'] in c.get('{http://www.w3.org/XML/1998/namespace}id')]
  if not cases:raise RuntimeError('No official OIDF cases selected')
  for engine in os.environ.get('OIDF_ENGINES','tinyactors,xstate').split(','):
   if engine not in ['tinyactors','xstate']:raise RuntimeError('Unknown actor runtime '+engine)
   fixture=start(['node','conformance/tls-fixture.mjs'],'provider-'+engine,env={**os.environ,'OIDF_ACTOR_RUNTIME':engine,'NODE_EXTRA_CA_CERTS':str(path/'cert.pem'),'OIDF_PROVIDER_PROFILE':'oidc-dynamic','CONFORMANCE_TLS_KEY':str(path/'key.pem'),'CONFORMANCE_TLS_CERT':str(path/'cert.pem')})
   for n in range(30):
    try:
     with urllib.request.urlopen('https://127.0.0.1:9443/__fixture/build',context=ctx,timeout=1) as r:json.load(r)
     break
    except Exception:time.sleep(.2)
   else:raise RuntimeError('Provider fixture did not start')
   for case in cases:
    assert any(m['testName']==case.get('module') for m in available),case.get('module')
    env={**os.environ,'NODE_EXTRA_CA_CERTS':str(path/'cert.pem'),'OIDF_CLIENT_AUTH':case.get('auth'),'OIDF_RESPONSE_MODE':case.get('response-mode'),'OIDF_RESPONSE_TYPE':case.get('response-type')};env.pop('OIDF_PLAN_ID',None)
    r=subprocess.run(['node','conformance/oidf-driver.mjs',case.get('module')],cwd=root,env=env,timeout=60);failed=failed or r.returncode!=0;completed+=1
   fixture.terminate();fixture.wait(timeout=5)
  if failed:raise RuntimeError('One or more official OIDF modules failed; inspect the external-run XML evidence')
  print(f'Official OIDF: {completed} current-source module/variant/runtime runs passed over verified TLS',flush=True)
 finally:
  for p in reversed(processes):p.terminate()
  for p in reversed(processes):
   try:p.wait(timeout=5)
   except subprocess.TimeoutExpired:p.kill();p.wait()
  for log in logs:log.close()
