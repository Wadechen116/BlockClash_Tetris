import 'reflect-metadata';
import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { ArgumentsHost } from '@nestjs/common';
import { ApiError } from '../src/errors';
import { Errors } from '../src/http';
import { TransactionBusyError } from '../src/transaction';

function respond(error: unknown) {
  let status = 0;
  let body: unknown;
  const headers = new Map<string, string>([['x-request-id', 'test-request-id']]);
  const logs: string[] = [];
  const response = { getHeader: (name: string) => headers.get(name),
    setHeader: (name: string, value: string) => { headers.set(name, value); },
    status: (code: number) => { status = code; return response; }, json: (value: unknown) => { body = value; } };
  const host = { switchToHttp: () => ({ getResponse: () => response, getRequest: () => ({ method: 'POST', path: '/v1/purchases' }) }) } as unknown as ArgumentsHost;
  const original = console.error;
  console.error = (message: string) => { logs.push(message); };
  try { new Errors().catch(error, host); } finally { console.error = original; }
  return { status, body, headers, logs };
}

test('exhausted contention becomes sanitized HTTP 503 with Retry-After and structured SQLSTATE', () => {
  const result = respond(new TransactionBusyError('40P01'));
  assert.equal(result.status, 503);
  assert.equal(result.headers.get('retry-after'), '1');
  assert.deepEqual(result.body, { error: { code: 'transaction_busy',
    message: 'Transaction contention prevented completion. Retry the same request identifier.' } });
  assert.deepEqual(JSON.parse(result.logs[0]!), { event: 'request_failed', requestId: 'test-request-id',
    method: 'POST', path: '/v1/purchases', sqlState: '40P01' });
});

test('unknown commit errors are sanitized and do not advertise an automatic retry', () => {
  const error = Object.assign(new Error('password=private; COMMIT outcome is unknown'), { code: 'ECONNRESET', query: 'sensitive SQL' });
  const result = respond(error);
  assert.equal(result.status, 500);
  assert.equal(result.headers.has('retry-after'), false);
  assert.deepEqual(result.body, { error: { code: 'internal_error', message: 'Service is temporarily unavailable.' } });
  assert.doesNotMatch(JSON.stringify({ logs: result.logs, body: result.body }), /password|private|sensitive|ECONNRESET/);
});

test('business errors preserve their response and receive no transaction-retry header', () => {
  const result = respond(new ApiError('insufficient_funds', 'Insufficient balance.', 409));
  assert.equal(result.status, 409);
  assert.equal(result.headers.has('retry-after'), false);
  assert.deepEqual(result.body, { error: { code: 'insufficient_funds', message: 'Insufficient balance.' } });
  assert.equal(result.logs.length, 0);
});
