// A minimal WebSocket echo server for websocket_web_test (node, no deps).
// Prints its port on stdout. Picks the first offered subprotocol; frames
// are echoed back with the same opcode; a close frame is answered.
import net from 'node:net';
import crypto from 'node:crypto';

const server = net.createServer((sock) => {
  let buf = Buffer.alloc(0);
  let open = false;
  sock.on('data', (d) => {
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
  });
  sock.on('error', () => {});
});
server.listen(0, '127.0.0.1', () => console.log(server.address().port));
