import { readdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import {
  createPrivateKey,
  createPublicKey,
  generateKeyPairSync,
  type KeyObject,
} from 'node:crypto';
import { ConfigError, type Logger, type SigningKeysConfig } from '@glob2/core';
import { signJwt, verifyJwt } from '@glob2/protocol/node';
import { ACCESS_TOKEN_TYPE, type PlatformJwks } from '@glob2/protocol';

const KID_PATTERN = /^[A-Za-z0-9._-]{1,128}$/;

export interface SigningKey {
  kid: string;
  publicKey: KeyObject;
  /** Absent for retired keys kept only for verification. */
  privateKey?: KeyObject;
}

function signingKey(key: KeyObject, where: string): KeyObject {
  if (key.asymmetricKeyType !== 'ed25519' && key.asymmetricKeyType !== 'ml-dsa-65') {
    throw new ConfigError(`${where}: signing keys must be Ed25519 or ML-DSA-65`);
  }
  return key;
}

export function signingKeyFromPem(kid: string, pem: string, where = kid): SigningKey {
  if (!KID_PATTERN.test(kid)) throw new ConfigError(`${where}: invalid key id ${kid}`);
  if (pem.includes('PRIVATE KEY')) {
    const privateKey = signingKey(createPrivateKey(pem), where);
    return { kid, privateKey, publicKey: createPublicKey(privateKey) };
  }
  return { kid, publicKey: signingKey(createPublicKey(pem), where) };
}

export function generateSigningKeyPem(algorithm: 'EdDSA' | 'ML-DSA-65' = 'EdDSA'): string {
  const { privateKey } =
    algorithm === 'EdDSA' ? generateKeyPairSync('ed25519') : generateKeyPairSync('ml-dsa-65');
  return privateKey.export({ format: 'pem', type: 'pkcs8' }).toString();
}

export class SigningKeys {
  private readonly keys: Map<string, SigningKey>;
  readonly active: SigningKey & { privateKey: KeyObject };

  private readonly access: SigningKey & { privateKey: KeyObject };

  constructor(keys: SigningKey[], activeKid?: string, accessKid?: string) {
    this.keys = new Map();
    for (const key of keys) {
      if (this.keys.has(key.kid)) throw new ConfigError(`duplicate signing key id ${key.kid}`);
      this.keys.set(key.kid, key);
    }
    const signers = keys.filter(
      (key) => key.privateKey && key.publicKey.asymmetricKeyType === 'ed25519',
    );
    let active: SigningKey | undefined;
    if (activeKid) {
      active = this.keys.get(activeKid);
      if (!active?.privateKey || active.publicKey.asymmetricKeyType !== 'ed25519') {
        throw new ConfigError(`JWT_ACTIVE_KID ${activeKid} is not a configured private key`);
      }
    } else if (signers.length === 1) {
      active = signers[0];
    } else {
      throw new ConfigError(
        signers.length === 0
          ? 'no signing key configured (JWT_KEYS_DIR or JWT_PRIVATE_KEY)'
          : 'several signing keys configured: set JWT_ACTIVE_KID',
      );
    }
    this.active = active as SigningKey & { privateKey: KeyObject };
    this.access = this.active;
    if (accessKid) {
      const access = this.keys.get(accessKid);
      if (!access?.privateKey || access.publicKey.asymmetricKeyType !== 'ml-dsa-65') {
        throw new ConfigError('JWT_ACCESS_KID requires an ML-DSA-65 private key');
      }
      this.access = { ...access, privateKey: access.privateKey };
    }
  }

  /** Generates a throwaway key (tests and local development). */
  static ephemeral(kid = 'dev'): SigningKeys {
    return new SigningKeys([signingKeyFromPem(kid, generateSigningKeyPem())]);
  }

  /**
   * Loads keys from the configured directory and environment. Without any
   * configured key, a local-development instance (http://localhost) gets an
   * ephemeral key; any other instance refuses to start.
   */
  static load(config: SigningKeysConfig | undefined, publicOrigin: string, logger: Logger) {
    const keys: SigningKey[] = [];
    if (config?.directory) {
      for (const file of readdirSync(config.directory).sort()) {
        const kid = /^(.+?)(\.pub)?\.pem$/.exec(file)?.[1];
        if (!kid) continue;
        const path = join(config.directory, file);
        keys.push(signingKeyFromPem(kid, readFileSync(path, 'utf8'), path));
      }
    }
    if (config?.inline) {
      keys.push(signingKeyFromPem(config.inline.kid, config.inline.pem, 'JWT_PRIVATE_KEY'));
    }
    if (keys.length === 0) {
      if (!config?.accessKid && /^http:\/\/(localhost|127\.0\.0\.1)(:\d+)?$/.test(publicOrigin)) {
        logger.warn('no signing keys configured; using an ephemeral development key');
        return SigningKeys.ephemeral();
      }
      throw new ConfigError('no signing keys configured: set JWT_KEYS_DIR or JWT_PRIVATE_KEY');
    }
    return new SigningKeys(keys, config?.activeKid, config?.accessKid);
  }

  sign(type: string, claims: object): string {
    const key = type === ACCESS_TOKEN_TYPE ? this.access : this.active;
    return signJwt(
      {
        alg: key.publicKey.asymmetricKeyType === 'ml-dsa-65' ? 'ML-DSA-65' : 'EdDSA',
        typ: type,
        kid: key.kid,
      },
      claims,
      key.privateKey,
    );
  }

  verify(token: string, options: { type: string; audience: string; now?: number }) {
    return verifyJwt(token, {
      ...options,
      leewaySeconds: 30,
      key: (kid) => {
        const key = this.keys.get(kid)?.publicKey;
        if (options.type !== ACCESS_TOKEN_TYPE || this.access !== this.active) {
          const expected = options.type === ACCESS_TOKEN_TYPE ? 'ml-dsa-65' : 'ed25519';
          if (key?.asymmetricKeyType !== expected) return undefined;
        }
        return key;
      },
    });
  }

  /** The signing key first, then every other key. */
  jwks(): PlatformJwks {
    const ordered = [this.active, ...[...this.keys.values()].filter((k) => k !== this.active)];
    return {
      keys: ordered.map((key) => {
        const jwk = key.publicKey.export({ format: 'jwk' });
        if (key.publicKey.asymmetricKeyType === 'ml-dsa-65') {
          if (typeof jwk.pub !== 'string')
            throw new ConfigError('ML-DSA public JWK export unavailable');
          return { kty: 'AKP', alg: 'ML-DSA-65', pub: jwk.pub, kid: key.kid, use: 'sig' };
        }
        const x = String(jwk.x);
        return { kty: 'OKP', crv: 'Ed25519', x, kid: key.kid, alg: 'EdDSA', use: 'sig' };
      }),
    };
  }
}
