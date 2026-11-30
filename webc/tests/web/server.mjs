// The server for the browser-backend tests (node, no deps). Prints its port
// on stdout.
//
// HTTP: the routes below (CORS allowed, as a browser would need).
// WebSocket (any upgrade): picks the first offered subprotocol, echoes
// frames back with the same opcode and answers a close frame.
import http from 'node:http';
import crypto from 'node:crypto';

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

const server = http.createServer(async (req, res) => {
  const body = [];
  for await (const c of req) body.push(c);
  const got = Buffer.concat(body);
  res.setHeader('Access-Control-Allow-Origin', '*');
  res.setHeader('Access-Control-Expose-Headers', '*');
  switch (req.url) {
    case '/length':
      res.writeHead(200, { 'Content-Length': 11, 'X-Test': 'yes' });
      return res.end('hello world');
    case '/chunked': // three pieces, apart: streamed, not buffered
      res.writeHead(200, { 'Content-Type': 'text/event-stream' });
      for (const p of ['data: 1\n\n', 'data: 2\n\n', 'data: [DONE]\n\n']) {
        res.write(p);
        await sleep(50);
      }
      return res.end();
    case '/404':
      res.writeHead(404, 'Not Found', { 'Content-Length': 4 });
      return res.end('nope');
    case '/echo':
      res.writeHead(201, {
        'X-Method': req.method,
        'X-Test': req.headers['x-test'] || 'none',
      });
      return res.end(got);
    case '/redirect':
      res.writeHead(302, { Location: '/length' });
      return res.end('moved');
    case '/forever':
      res.writeHead(200);
      for (let i = 0; i < 200 && !res.destroyed; i++) {
        res.write('tick ');
        await sleep(10);
      }
      return res.end();
    default:
      res.writeHead(500);
      return res.end('?');
  }
});

server.on('upgrade', (req, sock, rest) => {
  let buf = Buffer.from(rest);
  let open = false;
  const head = `GET ${req.url} HTTP/1.1\r\n` +
    Object.entries(req.headers).map(([k, v]) => `${k}: ${v}`).join('\r\n') +
    '\r\n\r\n';
  buf = Buffer.concat([Buffer.from(head), buf]);
  const onData = (d) => {
    buf = Buffer.concat([buf, d]);
    if (!open) {
      const end = buf.indexOf('\r\n\r\n');
      if (end < 0) return;
      const head = buf.subarray(0, end).toString();
      buf = buf.subarray(end + 4);
      const key = /sec-websocket-key: *(\S+)/i.exec(head)[1];
      const proto = /sec-websocket-protocol: *([^,\r\n]+)/i.exec(head);
      const accept = crypto.createHash('sha1')
        .update(key + '258EAFA5-E914-47DA-95CA-C5AB0DC85B11').digest('base64');
      sock.write('HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n' +
        'Connection: Upgrade\r\nSec-WebSocket-Accept: ' + accept + '\r\n' +
        (proto ? 'Sec-WebSocket-Protocol: ' + proto[1].trim() + '\r\n' : '') + '\r\n');
      open = true;
    }
    for (;;) {
      if (buf.length < 2) return;
      const op = buf[0] & 15;
      let len = buf[1] & 127, off = 2;
      if (len === 126) { if (buf.length < 4) return; len = buf.readUInt16BE(2); off = 4; }
      else if (len === 127) { if (buf.length < 10) return; len = Number(buf.readBigUInt64BE(2)); off = 10; }
      if (buf.length < off + 4 + len) return;
      const mask = buf.subarray(off, off + 4);
      const data = Buffer.from(buf.subarray(off + 4, off + 4 + len));
      for (let i = 0; i < len; i++) data[i] ^= mask[i & 3];
      buf = buf.subarray(off + 4 + len);
      const hdr = len < 126 ? Buffer.from([0x80 | op, len])
        : Buffer.from([0x80 | op, 126, len >> 8, len & 255]);
      sock.write(Buffer.concat([hdr, data]));
      if (op === 8) { sock.end(); return; }
    }
  };
  sock.on('data', onData);
  sock.on('error', () => {});
  onData(Buffer.alloc(0));
});
server.listen(0, '127.0.0.1', () => console.log(server.address().port));
