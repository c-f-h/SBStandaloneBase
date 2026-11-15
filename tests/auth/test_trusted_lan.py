"""Actual server in PIN-free mode: no credentials for all user-facing paths."""
import http.client,json,os,socket,subprocess,sys,tempfile,time
from pathlib import Path
with tempfile.TemporaryDirectory() as directory:
    with socket.socket() as reservation:
        reservation.bind(('127.0.0.1',0)); port=reservation.getsockname()[1]
    process=subprocess.Popen([sys.argv[1],'--port',str(port),'--config-dir',directory,'--web-root',sys.argv[2]],env=os.environ|{'SB_TRUSTED_LAN':'1','SB_CATALOG_SYNC_DISABLED':'1'},stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
    def call(path,method='GET',body=None,headers=None,host='127.0.0.1'):
        c=http.client.HTTPConnection(host,port,timeout=4)
        c.request(method,path,None if body is None else json.dumps(body),headers or {})
        r=c.getresponse(); result=(r.status,r.read(),dict(r.getheaders()));c.close();return result
    try:
        for _ in range(100):
            try:
                with socket.create_connection(('127.0.0.1',port),.1): break
            except OSError:time.sleep(.05)
        status,data,_=call('/api/auth/status');state=json.loads(data)
        assert status==200 and state['authenticated'] and state['pairingRequired'] is False
        for path in ['/webserver-settings','/overview-information','/api/local-playback/capabilities','/api/remote/status']:
            assert call(path)[0]==200,path
        status,data,headers=call('/api/auth/pair','POST',{}, {'Content-Type':'application/json'})
        assert status==200 and 'Set-Cookie' not in headers and 'pin' not in json.loads(data)
        assert call('/api/internal/local-playback/commands')[0]==403
        capability=(Path(directory)/'remote.capability').read_text().strip()
        status,data,_=call('/api/internal/web-access/start','POST',None,{'X-Remote-Capability':capability})
        assert status==200 and 'pin' not in json.loads(data) and json.loads(data)['pairingRequired'] is False
        assert call('/webserver-settings','PUT',{'port':port,'readonly':False,'name':'LAN test'},{'Content-Type':'application/json','Origin':'http://evil.invalid'})[0]==403
        (Path(directory)/'settings.conf').write_text('readonly=1\n')
        assert call('/webserver-settings','PUT',{'name':'Blocked'},{'Content-Type':'application/json'})[0]==403
        assert not json.loads(call('/api/local-playback/capabilities')[1])['ready']
        (Path(directory)/'settings.conf').write_text('readonly=0\n')
        with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as route:
            route.connect(('192.0.2.1',9));peer=route.getsockname()[0]
        payload={'api_version':1,'request_id':'native-without-pin','format':'mp3','audio_url':f'http://{peer}:12345/audio.mp3','track':{'title':'Native track','artist':'Artist','album':'Album'}}
        code,raw,_=call('/api/local-playback/sessions','POST',payload,{'Content-Type':'application/json'},host=peer)
        assert code==202,(code,raw)
        session=json.loads(raw);path='/api/local-playback/sessions/'+session['session_id']
        assert call(path,host=peer)[0]==200
        assert call(path)[0]==409,'Different actual TCP peer must not own native session'
        guard={k:session[k] for k in ('boot_id','generation')}
        assert call(path+'/commands','POST',guard|{'command_id':'stop','action':'stop'},{'Content-Type':'application/json'},host=peer)[0]==202
        print('PIN-free management/playback, disabled PIN issuance, internal capability, Origin and readonly checks passed')
    finally:
        process.terminate();process.wait(timeout=5)
