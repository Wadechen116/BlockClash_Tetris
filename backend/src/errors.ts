import { HttpException } from '@nestjs/common';

export class ApiError extends HttpException {
  constructor(public readonly code: string, message: string, status = 400) {
    super({ error: { code, message } }, status);
  }
}
