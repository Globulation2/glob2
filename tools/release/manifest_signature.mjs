// Detached pure ML-DSA-87 over the final downloads-manifest.json bytes.
import { createPrivateKey, createPublicKey, sign, verify } from 'node:crypto';
import { readFileSync, writeFileSync } from 'node:fs';

const [mode, manifestPath, signaturePath] = process.argv.slice(2);
if (!['sign', 'verify'].includes(mode) || !manifestPath || !signaturePath) {
  throw new Error('usage: manifest_signature.mjs sign|verify MANIFEST SIGNATURE');
}
const publicKey = createPublicKey(process.env.RELEASE_MLDSA_PUBLIC_KEY);
if (publicKey.asymmetricKeyType !== 'ml-dsa-87') throw new Error('expected ML-DSA-87 public key');
const manifest = readFileSync(manifestPath);
let signature;
if (mode === 'sign') {
  const privateKey = createPrivateKey(process.env.RELEASE_MLDSA_PRIVATE_KEY);
  if (privateKey.asymmetricKeyType !== 'ml-dsa-87') throw new Error('expected ML-DSA-87 private key');
  signature = sign(null, manifest, privateKey);
} else {
  signature = readFileSync(signaturePath);
}
if (!verify(null, manifest, publicKey, signature)) throw new Error('release signature verification failed');
if (mode === 'sign') writeFileSync(signaturePath, signature, { flag: 'wx' });
