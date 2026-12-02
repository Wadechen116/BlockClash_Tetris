import { CanActivate, ExecutionContext, Injectable } from '@nestjs/common';
import { createHash, timingSafeEqual } from 'node:crypto';
import type { Request } from 'express';
import { ApiError } from '../errors';
import { bearer } from '../security';

export interface AdminRequest extends Request { adminActor: string }

export function validAdminKey(candidate: unknown, expected = process.env.ADMIN_API_KEY,
  internal = process.env.INTERNAL_API_KEY): boolean {
  if (!expected || expected.length < 32 || expected.length > 4096 || /\s/u.test(expected)
    || expected === internal || typeof candidate !== 'string') return false;
  const supplied = Buffer.from(candidate, 'utf8');
  const configured = Buffer.from(expected, 'utf8');
  return supplied.length === configured.length && timingSafeEqual(supplied, configured);
}

export function actorFingerprint(key: string): string {
  return `key:${createHash('sha256').update(key, 'utf8').digest('hex').slice(0, 16)}`;
}

@Injectable()
export class AdminGuard implements CanActivate {
  canActivate(context: ExecutionContext): boolean {
    const request = context.switchToHttp().getRequest<AdminRequest>();
    let key = '';
    try { key = bearer(request.headers.authorization); } catch { /* Uniform denial. */ }
    if (!validAdminKey(key)) throw new ApiError('admin_unauthorized', 'Administrator authentication is required.', 403);
    request.adminActor = actorFingerprint(key);
    return true;
  }
}
