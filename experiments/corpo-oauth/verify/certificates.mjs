// Test certificates made in process: a test CA and the leaves it issues, as
// the client verifier's listeners and the project's TLS tests need them.
//
// Node can parse X.509 certificates (crypto.X509Certificate) but not make
// them, so this is a minimal DER encoder of exactly what a TLS test needs:
// version 3, a random positive serial, sha256WithRSAEncryption, one common
// name, a validity window, and the extensions basicConstraints, keyUsage,
// extendedKeyUsage (serverAuth), subjectAltName (DNS names and IP addresses),
// subjectKeyIdentifier and authorityKeyIdentifier (RFC 5280, section 4.1 and
// 4.2.1). The keys are RSA 2048 (crypto.generateKeyPairSync), so a TLS 1.0 or
// 1.1 handshake (a mutant's) finds a cipher suite as it did with openssl's
// certificates. Nothing here is for production use: these certificates only
// ever chain to a CA a test made a moment before.
import {X509Certificate, createHash, generateKeyPairSync, randomBytes, sign} from 'node:crypto';
import {isIP} from 'node:net';

// --- DER (ITU-T X.690) -------------------------------------------------------
function length(size) {
  if (size < 0x80) return Buffer.from([size]);
  const bytes = [];
  for (let rest = size; rest > 0; rest = Math.floor(rest / 256)) bytes.unshift(rest & 0xff);
  return Buffer.from([0x80 | bytes.length, ...bytes]);
}
const tlv = (tag, content) => Buffer.concat([Buffer.from([tag]), length(content.length), content]);
const sequence = (...items) => tlv(0x30, Buffer.concat(items));
const set = (...items) => tlv(0x31, Buffer.concat(items));
const explicit = (number, content) => tlv(0xa0 | number, content);
const octets = content => tlv(0x04, content);
const bits = (content, unused = 0) => tlv(0x03, Buffer.concat([Buffer.from([unused]), content]));
const boolean = value => tlv(0x01, Buffer.from([value ? 0xff : 0x00]));
const utf8 = text => tlv(0x0c, Buffer.from(text, 'utf8'));
const NULL = Buffer.from([0x05, 0x00]);

function integer(bytes) {
  let start = 0;
  while (start < bytes.length - 1 && bytes[start] === 0 && !(bytes[start + 1] & 0x80)) start++;
  const value = bytes.subarray(start);
  return tlv(0x02, value[0] & 0x80 ? Buffer.concat([Buffer.from([0]), value]) : value);
}

function oid(text) {
  const parts = text.split('.').map(Number);
  const bytes = [40 * parts[0] + parts[1]];
  for (const part of parts.slice(2)) {
    const groups = [];
    for (let rest = part; ; rest = Math.floor(rest / 128)) { groups.unshift(rest & 0x7f); if (rest < 128) break; }
    bytes.push(...groups.map((group, index) => index < groups.length - 1 ? group | 0x80 : group));
  }
  return tlv(0x06, Buffer.from(bytes));
}

// UTCTime for years before 2050, GeneralizedTime after (RFC 5280, 4.1.2.5).
function time(date) {
  const text = date.toISOString().replace(/[-:T]/g, '').slice(0, 14) + 'Z';
  return date.getUTCFullYear() < 2050 ? tlv(0x17, Buffer.from(text.slice(2))) : tlv(0x18, Buffer.from(text));
}

const OID = {
  sha256WithRSA: '1.2.840.113549.1.1.11', commonName: '2.5.4.3',
  basicConstraints: '2.5.29.19', keyUsage: '2.5.29.15', extendedKeyUsage: '2.5.29.37', serverAuth: '1.3.6.1.5.5.7.3.1',
  subjectAltName: '2.5.29.17', subjectKeyIdentifier: '2.5.29.14', authorityKeyIdentifier: '2.5.29.35',
};
const algorithm = sequence(oid(OID.sha256WithRSA), NULL);
const name = commonName => sequence(set(sequence(oid(OID.commonName), utf8(commonName))));
const extension = (id, value, critical = false) => sequence(oid(id), ...(critical ? [boolean(true)] : []), octets(value));

function ipBytes(text) {
  if (isIP(text) === 4) return Buffer.from(text.split('.').map(Number));
  const [head, tail = ''] = text.split('::');
  const groups = part => part ? part.split(':') : [];
  const all = [...groups(head), ...Array(8 - groups(head).length - groups(tail).length).fill('0'), ...groups(tail)];
  return Buffer.concat(all.map(group => { const value = Buffer.alloc(2); value.writeUInt16BE(parseInt(group, 16)); return value; }));
}

function keyIdentifier(publicKey) {
  return createHash('sha1').update(publicKey.export({type: 'spki', format: 'der'})).digest();
}

function pem(der, label) {
  return `-----BEGIN ${label}-----\n${der.toString('base64').match(/.{1,64}/g).join('\n')}\n-----END ${label}-----\n`;
}

// One certificate: subject (its common name and key), issuer (its common name
// and key; the subject's own for a self-signed one), ca, the names a leaf is for.
function certificate({subject, issuer, ca = false, names = [], days}) {
  const now = Date.now();
  const serial = randomBytes(16);
  serial[0] &= 0x7f;
  const extensions = [
    extension(OID.basicConstraints, ca ? sequence(boolean(true)) : sequence(), ca),
    extension(OID.keyUsage, ca ? bits(Buffer.from([0x06]), 1) : bits(Buffer.from([0xa0]), 5), true),
    ...(ca ? [] : [extension(OID.extendedKeyUsage, sequence(oid(OID.serverAuth)))]),
    ...(names.length ? [extension(OID.subjectAltName, sequence(...names.map(entry => isIP(entry) ? tlv(0x87, ipBytes(entry)) : tlv(0x82, Buffer.from(entry, 'ascii')))))] : []),
    extension(OID.subjectKeyIdentifier, octets(keyIdentifier(subject.publicKey))),
    extension(OID.authorityKeyIdentifier, sequence(tlv(0x80, keyIdentifier(issuer.publicKey)))),
  ];
  const tbs = sequence(
    explicit(0, integer(Buffer.from([2]))),
    integer(serial),
    algorithm,
    name(issuer.commonName),
    sequence(time(new Date(now - 60 * 60 * 1000)), time(new Date(now + days * 24 * 60 * 60 * 1000))),
    name(subject.commonName),
    subject.publicKey.export({type: 'spki', format: 'der'}),
    explicit(3, sequence(...extensions)),
  );
  const signature = sign('sha256', tbs, issuer.privateKey);
  return pem(sequence(tbs, algorithm, bits(signature)), 'CERTIFICATE');
}

function party(commonName) {
  const {publicKey, privateKey} = generateKeyPairSync('rsa', {modulusLength: 2048});
  return {commonName, publicKey, privateKey};
}

/** A test CA: {cert (PEM), key (PEM), issue(names, {selfSigned, days}) -> {key, cert}}.
    names are DNS names or IP addresses, the first the leaf's common name. */
export function createCA({commonName = 'Verifier Test CA', days = 2} = {}) {
  const authority = party(commonName);
  const cert = certificate({subject: authority, issuer: authority, ca: true, days});
  return {
    cert,
    key: authority.privateKey.export({type: 'pkcs8', format: 'pem'}),
    issue(names, {selfSigned = false, days: leafDays = days} = {}) {
      const leaf = party(names[0]);
      return {key: leaf.privateKey.export({type: 'pkcs8', format: 'pem'}), cert: certificate({subject: leaf, issuer: selfSigned ? leaf : authority, names, days: leafDays})};
    },
  };
}

/** Whether a PEM certificate parses and, given an issuer's, is signed by it. */
export function checkCertificate(cert, issuer) {
  const parsed = new X509Certificate(cert);
  return issuer ? parsed.verify(new X509Certificate(issuer).publicKey) : true;
}
