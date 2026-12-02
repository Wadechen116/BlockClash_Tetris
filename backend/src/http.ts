import { randomUUID } from 'node:crypto';
import { ArgumentsHost, Catch, ExceptionFilter } from '@nestjs/common';
import type { NestExpressApplication } from '@nestjs/platform-express';
import type { Request, Response } from 'express';
import { json } from 'express';
import { ApiError } from './errors';
import { sqlStateOf, TransactionBusyError } from './transaction';

@Catch()
export class Errors implements ExceptionFilter {
  catch(error: unknown, host: ArgumentsHost): void {
    const response = host.switchToHttp().getResponse<Response>();
    const request = host.switchToHttp().getRequest<Request>();
    // Nest may enter through an ESM adapter while tests/application load CommonJS. Recognize
    // its public exception interface across loader boundaries, never reflect an arbitrary message.
    const httpError = error && typeof error === 'object' && 'getStatus' in error && typeof error.getStatus === 'function'
      && 'getResponse' in error && typeof error.getResponse === 'function' ? error as { getStatus(): unknown } : undefined;
    const parserType = error && typeof error === 'object' && 'type' in error ? error.type : '';
    const candidate = httpError ? Number(httpError.getStatus()) : parserType === 'entity.parse.failed' ? 400
      : parserType === 'entity.too.large' ? 413 : parserType === 'encoding.unsupported' || parserType === 'charset.unsupported' ? 415 : 500;
    const status = Number.isInteger(candidate) && candidate >= 400 && candidate <= 599 ? candidate : 500;
    const body = error instanceof ApiError ? error.getResponse() : {
      error: { code: status === 400 ? 'invalid_request' : status === 404 ? 'not_found' : status === 413 ? 'request_too_large' : status === 415 ? 'unsupported_media_type' : 'internal_error',
        message: status >= 500 ? 'Service is temporarily unavailable.' : 'Request could not be processed.' },
    };
    if (error instanceof TransactionBusyError) response.setHeader('retry-after', String(error.retryAfterSeconds));
    if (status >= 500) {
      const sqlState = sqlStateOf(error);
      console.error(JSON.stringify({ event: 'request_failed', requestId: response.getHeader('x-request-id'), method: request.method,
        path: request.path, ...(sqlState ? { sqlState } : {}) }));
    }
    response.status(status).json(body);
  }
}

export function configureHttp(app: NestExpressApplication): void {
  // No browser UI or implicit X-Forwarded-For trust. Internal paths require private ingress policy.
  app.use((request: Request, response: Response, next: () => void) => {
    const started = performance.now();
    const requestId = randomUUID();
    response.setHeader('x-request-id', requestId);
    response.setHeader('cache-control', 'no-store');
    response.setHeader('x-content-type-options', 'nosniff');
    response.on('finish', () => console.log(JSON.stringify({ event: 'http_request', requestId,
      method: request.method, path: request.path, status: response.statusCode, durationMs: Math.round(performance.now() - started) })));
    next();
  });
  const transcriptParser = json({ limit: '2mb', inflate: false });
  const presenceParser = json({ limit: '1mb', inflate: false });
  const localizedCatalogParser = json({ limit: '256kb', inflate: false });
  app.use((request: Request, response: Response, next: () => void) => {
    if (request.method === 'POST' && (request.path === '/v1/p2p/settle'
      || request.path === '/internal/v1/matches/commit')) transcriptParser(request, response, next);
    else if (request.method === 'POST' && request.path === '/internal/v1/presence/heartbeat') presenceParser(request, response, next);
    else if ((request.method === 'POST' && request.path === '/admin/v1/catalog')
      || (request.method === 'PATCH' && /^\/admin\/v1\/catalog\/[^/]+$/.test(request.path))) localizedCatalogParser(request, response, next);
    else next();
  });
  app.useBodyParser('json', { limit: '16kb', inflate: false });
  app.useGlobalFilters(new Errors());
}
