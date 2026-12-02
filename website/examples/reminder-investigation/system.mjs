export const components = {
  browser: { label: 'Staff browser', kind: 'service' },
  scheduler: { label: 'Scheduler', chart: 'scheduler' },
  monitor: { label: 'Monitor', chart: 'reminders' },
  worker: { label: 'Report worker', kind: 'service' },
  delivery: { label: 'Delivery rule', chart: 'staff-delivery' },
  recipients: { label: 'Recipient records', kind: 'service' },
  inbox: { label: 'Mail inbox', kind: 'service' },
  property: { label: 'Property check', chart: 'reminder-property' },
};

export const chartNames = [...Object.values(components).flatMap(part => part.chart ? [part.chart] : []), 'delivery-policy'];
export const readCharts = async read => Object.fromEntries(await Promise.all(chartNames.map(async name => [name, await read(`${name}.scxml`)])));

export const processors = {
  report: 'urn:reminders:report',
  schedule: 'urn:reminders:schedule',
  recipients: 'urn:reminders:mail',
  staffDelivery: 'urn:reminders:staff-delivery',
  inbox: 'urn:reminders:delivery',
  property: 'urn:reminders:property',
};

// Field names and types are checked at each actor or service boundary.
export const contracts = {
  'http.request': ['browser', 'monitor', { path: 'string' }],
  'schedule.toggle': ['scheduler', 'scheduler', {}],
  'schedule.tick': ['scheduler', 'scheduler', {}],
  'schedule.manual': ['scheduler', 'scheduler', {}],
  'schedule.skipped': ['scheduler', 'scheduler', {}],
  'schedule.requested': ['scheduler', 'monitor', {}],
  'report.started': ['monitor', 'worker', { origin: 'string' }],
  'report.blocked': ['monitor', 'worker', {}],
  'report.finished': ['worker', 'monitor', {}],
  'report.completed': ['monitor', 'worker', {}],
  'notice.send': ['monitor', 'recipients', { recipient: 'string', staffID: 'nullableString' }],
  'delivery.requested': ['recipients', 'delivery', { recipient: 'string', run: 'integer', day: 'integer', previousDay: 'nullableInteger', hasStaffRecord: 'boolean' }],
  'delivery.approved': ['delivery', 'inbox', { recipient: 'string', run: 'integer' }],
  'delivery.decided': ['delivery', 'inbox', { recipient: 'string', run: 'integer', day: 'integer', previousDay: 'nullableInteger', approved: 'boolean' }],
  'delivery.skipped': ['delivery', 'inbox', { recipient: 'string', run: 'integer' }],
  'notice.delivered': ['inbox', 'property', { recipient: 'string', day: 'integer', run: 'integer' }],
  'property.failed': ['property', 'property', { recipient: 'string', run: 'integer' }],
  'property.holding': ['property', 'property', {}],
};

const types = {
  integer: Number.isInteger,
  nullableInteger: value => value === null || Number.isInteger(value),
  string: value => typeof value === 'string',
  nullableString: value => value === null || typeof value === 'string',
  boolean: value => typeof value === 'boolean',
};

export function message(event, data = {}) {
  const [from, to, fields] = contracts[event];
  for (const [field, type] of Object.entries(fields)) {
    if (!types[type](data[field])) throw new TypeError(`${event} requires ${field} (${type})`);
  }
  return { event, from, to, data };
}

export const connections = [...new Map(Object.values(contracts).filter(([from, to]) => from !== to)
  .map(([from, to]) => [`${from}:${to}`, [from, to]])).values()];
