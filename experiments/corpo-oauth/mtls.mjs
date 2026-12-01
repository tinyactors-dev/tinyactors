// The client certificate of a mutual-TLS connection, as the gateway hands it to
// the charts (feature mtls-client-auth, RFC 8705): the TLS handshake proved the
// client holds the certificate's private key; Node's TLS layer says whether the
// certificate chains to a CA the server trusts (requestCert with ca, and
// rejectUnauthorized false so the charts, not the handshake, decide).
import {createHash} from 'node:crypto';

// RFC 4514 2.4: the characters escaped in an attribute value.
const escapeValue=value=>value.replace(/[\\,+"<>;=]/g,c=>'\\'+c).replace(/^[ #]/,c=>'\\'+c).replace(/ $/,'\\ ');
/** A certificate's subject as an RFC 4514 string: the RDNs most specific first. */
export function subjectDN(subject){
  return String(subject).split('\n').filter(Boolean).map(line=>{const at=line.indexOf('=');return line.slice(0,at)+'='+escapeValue(line.slice(at+1))}).reverse().join(',');
}
/** The DNS names of a certificate's subjectAltName, lower case. */
export function dnsNames(subjectAltName){
  return String(subjectAltName||'').split(/,\s*/).filter(entry=>entry.startsWith('DNS:')).map(entry=>entry.slice(4).toLowerCase());
}
/** {thumbprint, subject, dnsNames, trusted} of the TLS client certificate of
    req's connection, or null: thumbprint is x5t#S256, base64url(SHA-256(DER))
    (RFC 8705 3.1). */
export function tlsClientCertificate(req){
  const socket=req.socket;if(!socket||typeof socket.getPeerX509Certificate!=='function')return null;
  const certificate=socket.getPeerX509Certificate();if(!certificate)return null;
  return{thumbprint:createHash('sha256').update(certificate.raw).digest('base64url'),subject:subjectDN(certificate.subject),dnsNames:dnsNames(certificate.subjectAltName),trusted:socket.authorized===true};
}
