'use strict';

/**
 * TouchVox Dashboard Server
 * ─────────────────────────
 * POST /message         – ESP32 sends patient call (JSON body)
 * POST /acknowledge     – nurse dashboard confirms receipt
 * GET  /status/:id      – ESP32 polls to trigger confirmation buzz
 * GET  /messages        – initial load of all active room states
 *
 * Every inbound POST is immediately broadcast to all connected
 * dashboard browsers via Socket.io — no polling, zero delay.
 */

const express   = require('express');
const http      = require('http');
const { Server } = require('socket.io');
const path      = require('path');

const app        = express();
const httpServer = http.createServer(app);
const io         = new Server(httpServer, {
  cors: { origin: '*', methods: ['GET', 'POST'] }
});

// ── Middleware ────────────────────────────────────────────────────────────────
app.use(express.json());
app.use(express.static(path.join(__dirname, 'public')));

// ── In-memory store ───────────────────────────────────────────────────────────
// messageStore : Map<messageId, entry>
// roomLatest   : Map<roomNumber, messageId>  (one active card per room)
const messageStore = new Map();
const roomLatest   = new Map();

// ── POST /message ─────────────────────────────────────────────────────────────
// Body: { roomNumber, patientName, messageId, messageType?, timestamp }
// timestamp should be Unix ms from device (NTP-synced preferred).
// If the device cannot supply a real epoch, send millis() — the lag
// columns in the dashboard will show "N/A" rather than a wrong number.
app.post('/message', (req, res) => {
  const { roomNumber, patientName, messageId, messageType, timestamp } = req.body;

  if (!roomNumber || !messageId) {
    return res.status(400).json({ error: 'roomNumber and messageId are required' });
  }

  const serverTimestamp = Date.now();

  // Treat device timestamps < year-2000 epoch as relative (millis) and discard
  // for lag purposes — avoids wild negative numbers.
  const deviceTs = (timestamp && timestamp > 946684800000) ? Number(timestamp) : null;
  const httpLag  = deviceTs !== null ? serverTimestamp - deviceTs : null;

  const entry = {
    roomNumber:      String(roomNumber),
    patientName:     patientName   || 'Unknown Patient',
    messageId:       String(messageId),
    messageType:     messageType   || inferType(messageId),
    deviceTimestamp: deviceTs,
    serverTimestamp,
    httpLag,
    acknowledged:    false,
    acknowledgedAt:  null
  };

  messageStore.set(entry.messageId, entry);
  roomLatest.set(entry.roomNumber, entry.messageId);

  // Console record — useful when watching Render logs
  console.log(
    `[RECV] ${new Date(serverTimestamp).toISOString()} | ` +
    `Room ${entry.roomNumber} | ${entry.patientName} | ` +
    `type=${entry.messageType} | msgId=${entry.messageId}` +
    (httpLag !== null ? ` | HTTP lag=${httpLag}ms` : ' | HTTP lag=N/A (no NTP)')
  );

  // Instant push to all dashboard clients
  io.emit('newMessage', entry);

  res.json({
    status: 'ok',
    serverTimestamp,
    httpLag
  });
});

// ── POST /acknowledge ─────────────────────────────────────────────────────────
// Body: { messageId }
app.post('/acknowledge', (req, res) => {
  const { messageId } = req.body;
  if (!messageId) return res.status(400).json({ error: 'messageId required' });

  const entry = messageStore.get(String(messageId));
  if (!entry) return res.status(404).json({ error: 'Message not found' });

  entry.acknowledged  = true;
  entry.acknowledgedAt = Date.now();

  console.log(
    `[ACK ] ${new Date().toISOString()} | ` +
    `Room ${entry.roomNumber} | msgId=${entry.messageId} | ` +
    `response time=${entry.acknowledgedAt - entry.serverTimestamp}ms`
  );

  // Broadcast acknowledgment so every open dashboard tab updates instantly
  io.emit('messageAcknowledged', {
    messageId:      entry.messageId,
    roomNumber:     entry.roomNumber,
    acknowledgedAt: entry.acknowledgedAt
  });

  res.json({ status: 'acknowledged', acknowledgedAt: entry.acknowledgedAt });
});

// ── GET /status/:messageId ────────────────────────────────────────────────────
// ESP32 polls this (e.g. every 1-2 s) to know when to buzz the wearable.
app.get('/status/:messageId', (req, res) => {
  const entry = messageStore.get(req.params.messageId);
  if (!entry) return res.status(404).json({ error: 'Not found' });

  res.json({
    messageId:      entry.messageId,
    acknowledged:   entry.acknowledged,
    acknowledgedAt: entry.acknowledgedAt
  });
});

// ── GET /messages ─────────────────────────────────────────────────────────────
// Returns the latest active entry per room (used on dashboard page-load).
app.get('/messages', (req, res) => {
  const latest = [];
  for (const [, msgId] of roomLatest) {
    const e = messageStore.get(msgId);
    if (e) latest.push(e);
  }
  res.json(latest);
});

// ── Helpers ───────────────────────────────────────────────────────────────────
function inferType(messageId) {
  // Try to pull a type token from ids like "room101-pain-1234567"
  const parts = String(messageId).split(/[-_]/);
  return parts.length >= 2 ? parts[1] : 'alert';
}

// ── Socket.io connection logging ─────────────────────────────────────────────
io.on('connection', (socket) => {
  console.log(`[SOCK] Client connected  | id=${socket.id} | total=${io.engine.clientsCount}`);
  socket.on('disconnect', () => {
    console.log(`[SOCK] Client disconnected | id=${socket.id}`);
  });
});

// ── Start ─────────────────────────────────────────────────────────────────────
const PORT = process.env.PORT || 3000;
httpServer.listen(PORT, () => {
  console.log(`TouchVox server listening on port ${PORT}`);
  console.log(`Dashboard → http://localhost:${PORT}`);
});
