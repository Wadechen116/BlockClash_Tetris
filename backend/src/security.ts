import { CanActivate, ExecutionContext, Inject, Injectable } from '@nestjs/common';
import { timingSafeEqual } from 'node:crypto';
import { isIP } from 'node:net';
import type { Request } from 'express';
import { AuthService } from './auth.service';
import type { Profile } from './contracts';
import { ApiError } from './errors';

export interface PlayerRequest extends Request { player: Profile }

export function bearer(header: unknown): string {
  if (typeof header !== 'string' || !/^Bearer [^\s]+$/.test(header)) throw new ApiError('invalid_token', 'Authentication is required.', 401);
  return header.slice(7);
}

@Injectable()
export class PlayerGuard implements CanActivate {
  constructor(@Inject(AuthService) private readonly auth: AuthService) {}
  async canActivate(context: ExecutionContext): Promise<boolean> {
    const request = context.switchToHttp().getRequest<PlayerRequest>();
    request.player = await this.auth.authenticate(bearer(request.headers.authorization));
    return true;
  }
}

export function validInternalKey(candidate: unknown, expected = process.env.INTERNAL_API_KEY): boolean {
  if (!expected || expected.length < 32 || typeof candidate !== 'string') return false;
  const supplied = Buffer.from(candidate, 'utf8');
  const configured = Buffer.from(expected, 'utf8');
  return supplied.length === configured.length && timingSafeEqual(supplied, configured);
}

@Injectable()
export class InternalGuard implements CanActivate {
  canActivate(context: ExecutionContext): boolean {
    const request = context.switchToHttp().getRequest<Request>();
    let token = '';
    try { token = bearer(request.headers.authorization); } catch { /* Uniform denial. */ }
    if (!validInternalKey(token)) throw new ApiError('internal_unauthorized', 'Internal authentication is required.', 401);
    return true;
  }
}

@Injectable()
export class RateGuard implements CanActivate {
  private readonly buckets = new Map<string, { count: number; reset: number }>();
  canActivate(context: ExecutionContext): boolean {
    const request = context.switchToHttp().getRequest<Request>();
    const now = Date.now();
    const guest = request.path === '/v1/auth/guest';
    // Only the trusted gateway may assert the client's transport address. Never trust ordinary
    // X-Forwarded-For or unsigned client headers; player bearer authorization remains separate.
    const gateway = validInternalKey(request.headers['x-tetris-gateway-key']);
    const suppliedAddress = request.headers['x-tetris-client-address'];
    const clientAddress = gateway && typeof suppliedAddress === 'string' && isIP(suppliedAddress)
      ? suppliedAddress : request.ip ?? request.socket.remoteAddress;
    const internal = request.path.startsWith('/internal/') && (() => {
      try { return validInternalKey(bearer(request.headers.authorization)); } catch { return false; }
    })();
    const key = `${internal ? 'worker' : clientAddress}:${guest ? 'guest' : 'api'}`;
    let bucket = this.buckets.get(key);
    if (!bucket || bucket.reset <= now) {
      if (this.buckets.size >= 10000) {
        for (const [oldKey, old] of this.buckets) if (old.reset <= now) this.buckets.delete(oldKey);
        if (this.buckets.size >= 10000) throw new ApiError('rate_limited', 'Service is busy. Retry later.', 429);
      }
      bucket = { count: 0, reset: now + 60000 };
      this.buckets.set(key, bucket);
    }
    if (++bucket.count > (internal ? 2400 : guest ? 10 : 240)) throw new ApiError('rate_limited', 'Too many requests. Retry later.', 429);
    return true;
  }
}
