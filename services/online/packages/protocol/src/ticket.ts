// Match tickets: EdDSA (Ed25519) JWTs the platform issues to each player when a
// match starts or a player reconnects. The relay verifies them against the
// platform's JWKS (/.well-known/jwks.json) and trusts nothing else.
import { Type, type Static } from 'typebox';
import { HttpsOrWssUrl, Open, SeatIndex, Uuid } from './common.ts';
import { SimVersion } from './simVersion.ts';

/** JOSE header `typ` of a match ticket. */
export const MATCH_TICKET_TYPE = 'glob2-match+jwt';
/** `aud` claim of a match ticket. */
export const MATCH_TICKET_AUDIENCE = 'glob2-relay';
/** JOSE header `typ` of an access token (RFC 9068); never accepted as a ticket. */
export const ACCESS_TOKEN_TYPE = 'at+jwt';
/** Signing algorithm of native match tickets and skin assertions. */
export const PLATFORM_JWT_ALGORITHM = 'EdDSA';

export const MatchTicketHeader = Open(
  {
    alg: Type.Literal(PLATFORM_JWT_ALGORITHM),
    typ: Type.Literal(MATCH_TICKET_TYPE),
    kid: Type.String({ minLength: 1, maxLength: 128 }),
  },
  { description: 'JOSE header of a match ticket.' },
);
export type MatchTicketHeader = Static<typeof MatchTicketHeader>;

export const MatchTicketClaims = Open(
  {
    iss: Type.String({ description: 'Instance origin, e.g. https://play.example.org.' }),
    aud: Type.Literal(MATCH_TICKET_AUDIENCE),
    sub: Uuid,
    jti: Uuid,
    iat: Type.Integer({ minimum: 0 }),
    nbf: Type.Optional(Type.Integer({ minimum: 0 })),
    exp: Type.Integer({ minimum: 0 }),
    matchId: Uuid,
    seat: SeatIndex,
    accountId: Uuid,
    simVersion: SimVersion,
    humanSeats: Type.Array(SeatIndex, {
      minItems: 1,
      maxItems: 12,
      uniqueItems: true,
      description:
        'Every human seat of the match; identical in all tickets of a match so the relay knows whom to wait for.',
    }),
    relayUrl: HttpsOrWssUrl,
    entitlements: Type.Array(Type.String({ maxLength: 64 }), {
      maxItems: 64,
      description: 'Entitlement keys of the account. Relays ignore them today.',
    }),
    chat: Type.Optional(
      Type.Boolean({
        description:
          'False when a human player of the match may not use chat (age band not 13_plus). The relay then drops every chat order of the match, from any seat, once any ticket of the match says false. Absent means true.',
      }),
    ),
  },
  {
    description:
      'Claims of a match ticket. `sub` equals `accountId`. Relays check that all tickets of a match agree on simVersion and humanSeats.',
  },
);
export type MatchTicketClaims = Static<typeof MatchTicketClaims>;

// ------------------------------------------------------------ access tokens

/** `aud` claim of an access token: the platform's own API. */
export const ACCESS_TOKEN_AUDIENCE = 'glob2-platform';

export const AccessTokenHeader = Open(
  {
    alg: Type.Union([Type.Literal(PLATFORM_JWT_ALGORITHM), Type.Literal('ML-DSA-65')]),
    typ: Type.Literal(ACCESS_TOKEN_TYPE),
    kid: Type.String({ minLength: 1, maxLength: 128 }),
  },
  { description: 'JOSE header of an access token (RFC 9068 `at+jwt`).' },
);
export type AccessTokenHeader = Static<typeof AccessTokenHeader>;

export const AccessTokenClaims = Open(
  {
    iss: Type.String({ description: 'Instance origin.' }),
    aud: Type.Literal(ACCESS_TOKEN_AUDIENCE),
    sub: Uuid,
    jti: Uuid,
    iat: Type.Integer({ minimum: 0 }),
    exp: Type.Integer({ minimum: 0 }),
    client_id: Type.String({ maxLength: 64, description: 'Client platform that signed in.' }),
    sid: Uuid,
    kind: Type.Union([Type.Literal('guest'), Type.Literal('registered')]),
    role: Type.Union([Type.Literal('user'), Type.Literal('moderator'), Type.Literal('admin')]),
  },
  {
    description:
      'Claims of an access token. `sub` is the account id, `sid` the refresh-token family (one sign-in). The platform re-reads account status on use, so a ban takes effect before expiry.',
  },
);
export type AccessTokenClaims = Static<typeof AccessTokenClaims>;

/** One public Ed25519 key of the platform (RFC 8037 OKP JWK). */
const Ed25519Jwk = Open({
  kty: Type.Literal('OKP'),
  crv: Type.Literal('Ed25519'),
  x: Type.String({ pattern: '^[A-Za-z0-9_-]{43}$' }),
  kid: Type.String({ minLength: 1, maxLength: 128 }),
  alg: Type.Literal(PLATFORM_JWT_ALGORITHM),
  use: Type.Literal('sig'),
});

export const PlatformJwk = Type.Union([
  Ed25519Jwk,
  Open({
    kty: Type.Literal('AKP'),
    alg: Type.Literal('ML-DSA-65'),
    pub: Type.String({ pattern: '^[A-Za-z0-9_-]{2603}$' }),
    kid: Type.String({ minLength: 1, maxLength: 128 }),
    use: Type.Literal('sig'),
  }),
]);

export const PlatformJwks = Open(
  { keys: Type.Array(PlatformJwk) },
  {
    description:
      'GET /.well-known/jwks.json: every key that may have signed a live access token or ticket, the signing key first.',
  },
);
export type PlatformJwks = Static<typeof PlatformJwks>;
