import { Body, Controller, Get, HttpCode, Inject, Post, UseGuards } from '@nestjs/common';
import { AdminGuard } from '../admin/security';
import { InternalGuard, RateGuard } from '../security';
import { PresenceService } from './presence.service';

@Controller('internal/v1/presence')
@UseGuards(RateGuard, InternalGuard)
export class PresenceInternalController {
  constructor(@Inject(PresenceService) private readonly presence: PresenceService) {}

  @Post('heartbeat')
  @HttpCode(200)
  heartbeat(@Body() body: unknown) { return this.presence.heartbeat(body); }
}

@Controller('admin/v1')
@UseGuards(RateGuard, AdminGuard)
export class PresenceAdminController {
  constructor(@Inject(PresenceService) private readonly presence: PresenceService) {}

  @Get('overview')
  overview() { return this.presence.overview(); }
}
