// The Worker's code in front of the assets (worker.mjs), for the local
// server (kit/tools/serve.mjs): with TICKET_KEY set, /presence/ticket
// answers as the Worker does, for a presence server run here (COUNTRY,
// default EE).
import { issue } from './ticket.mjs';

export async function answer(path, request, response) {
  if (path !== '/presence/ticket') return false;
  if (!process.env.TICKET_KEY) {
    response.writeHead(503).end();
    return true;
  }
  response.writeHead(200, { 'content-type': 'application/json', 'cache-control': 'no-store' });
  response.end(JSON.stringify({ ticket: await issue(process.env.TICKET_KEY, process.env.COUNTRY ?? 'EE') }));
  return true;
}
