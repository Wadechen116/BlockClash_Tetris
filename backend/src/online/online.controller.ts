import { Body, CanActivate, Controller, ExecutionContext, Get, HttpCode, Inject, Injectable, Param, Post, UseGuards } from '@nestjs/common';
import { ApiError } from '../errors';
import { InternalGuard, RateGuard } from '../security';
import { OnlineService } from './online.service';

@Injectable()
export class OnlineEnabledGuard implements CanActivate {
  canActivate(_context: ExecutionContext): boolean {
    if (process.env.ONLINE_RESERVATIONS_ENABLED !== 'true') throw new ApiError('reservations_disabled', 'Online reservations are not enabled.', 503);
    return true;
  }
}
@Controller('internal/v1/matches')
@UseGuards(RateGuard, InternalGuard)
export class OnlineController {
  constructor(@Inject(OnlineService) private readonly service: OnlineService) {}
  @Post('reserve') @HttpCode(200)
  @UseGuards(OnlineEnabledGuard)
  reserve(@Body() body: unknown) { return this.service.reserve(body); }
  @Post('commit') @HttpCode(200)
  commit(@Body() body: unknown) { return this.service.commit(body); }
  @Post('release') @HttpCode(200)
  release(@Body() body: unknown) { return this.service.release(body); }
  @Get(':matchId/reservation')
  reservation(@Param('matchId') id: string) { return this.service.reservation(id); }
}
