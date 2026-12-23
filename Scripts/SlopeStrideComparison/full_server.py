"""One foreground local runner. Interrupt this process to stop the server and its current job."""
import argparse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import secrets
from threading import Event, Lock, Thread
import webbrowser

from full_capture import HERE, OUT, encode, parameters, require
from full_library import HEX, catalog, replay_parts, request


PIVOT = OUT / 'Pivot' / 'index.html'
LOCK_PIVOT = OUT / 'LockPivot' / 'index.html'


class Bench:
    def __init__(self):
        self.lock = Lock()
        self.token = secrets.token_hex(24)
        self.cancel = Event()
        self.worker = None
        self.status = self.result = self.error = ''

    def snapshot(self):
        with self.lock:
            latest, archived = {}, {}
            for record in catalog():
                key = encode(record['params'])
                item = dict(id=record['id'],params=record['params'],baseline=record.get('baseline'))
                current = latest.setdefault(key,item)
                if item['baseline'] and not current['baseline']:
                    archived.setdefault(key,dict(item,archived=True))
            return dict(token=self.token,busy=self.worker is not None,status=self.status,pivot=PIVOT.is_file(),
                        lockpivot=LOCK_PIVOT.is_file(),
                        result=self.result,error=self.error,records=[*latest.values(),*archived.values()])

    def start(self,p):
        p = parameters(p)
        with self.lock:
            if self.worker:
                return False
            self.cancel.clear()
            self.status,self.result,self.error = 'Подготовка записи','',''
            self.worker = Thread(target=self.run,args=(p,),daemon=False)
            self.worker.start()
            return True

    def run(self,p):
        def progress(message):
            with self.lock:
                self.status = message

        result = status = error = ''
        try:
            result,status = request(p,progress,self.cancel.is_set)
        except Exception as exc:
            print(type(exc).__name__,exc,flush=True)
            error = str(exc) if isinstance(exc,ValueError) else 'Не удалось проверить запись. Подробности в окне стенда.'
        finally:
            with self.lock:
                self.result,self.status,self.error = result,status,error
                self.worker = None


class Handler(BaseHTTPRequestHandler):
    def log_message(self,*args):
        pass

    def setup(self):
        super().setup()
        self.connection.settimeout(10)

    def send(self,data,code=200,html=False):
        return self.send_parts([data if html else encode(data).encode()],code,html)

    def send_parts(self,parts,code=200,html=False):
        self.send_response(code)
        self.send_header('Content-Type',('text/html' if html else 'application/json')+'; charset=utf-8')
        self.send_header('Content-Length',str(sum(map(len,parts))))
        self.send_header('X-Content-Type-Options','nosniff')
        self.send_header('X-Frame-Options','DENY')
        self.send_header('Cache-Control','no-store')
        self.end_headers()
        for part in parts:
            self.wfile.write(part)

    def local(self):
        host = f'127.0.0.1:{self.server.server_port}'
        return self.headers.get_all('Host') == [host] and self.headers.get('Origin','http://'+host)=='http://'+host

    def do_GET(self):
        if not self.local():
            return self.send({},403)
        if self.path=='/':
            return self.send((HERE/'full.template').read_bytes(),html=True)
        if self.path=='/pivot' and PIVOT.is_file():
            return self.send(PIVOT.read_bytes(),html=True)
        if self.path=='/lockpivot' and LOCK_PIVOT.is_file():
            return self.send(LOCK_PIVOT.read_bytes(),html=True)
        if self.path=='/api/state':
            return self.send(self.server.bench.snapshot())
        name = self.path.removeprefix('/api/record/')
        if HEX.fullmatch(name):
            try:
                parts = replay_parts(name)
            except (ValueError,OSError,EOFError,KeyError):
                return self.send(dict(error='Запись не прошла проверку. Повтори расчёт.'),404)
            return self.send_parts(parts)
        self.send({},404)

    def do_POST(self):
        bench = self.server.bench
        if not (self.local() and self.headers.get('Origin') and self.headers.get('X-Token')==bench.token):
            return self.send({},403)
        if self.path not in ('/api/run','/api/cancel'):
            return self.send({},404)
        try:
            size = int(self.headers.get('Content-Length','0'))
            require(self.headers.get_content_type()=='application/json' and 0<size<=4096 and
                    'Transfer-Encoding' not in self.headers,'Некорректный запрос')
            p = json.loads(self.rfile.read(size))
            if self.path=='/api/cancel':
                require(p=={},'Некорректная отмена')
                bench.cancel.set()
            elif not bench.start(p):
                return self.send(dict(error='Идёт расчёт. Дождись завершения или отмени его.'),409)
        except (ValueError,TypeError,ArithmeticError,RecursionError) as exc:
            return self.send(dict(error=str(exc)[:240]),400)
        self.send(dict(ok=True))


def serve(port,open_browser):
    with ThreadingHTTPServer(('127.0.0.1',port),Handler) as server:
        server.bench = Bench()
        url = f'http://127.0.0.1:{server.server_port}/'
        print(url,'   Ctrl+C stops the runner',flush=True)
        if open_browser:
            webbrowser.open(url)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass
        finally:
            server.bench.cancel.set()
            worker = server.bench.worker
            if worker:
                worker.join()


if __name__=='__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--port',type=int,default=0)
    parser.add_argument('--open',action='store_true')
    args = parser.parse_args()
    serve(args.port,args.open)
