import { Body, Controller, Get, HttpCode, Inject, Param, Post, Req, UseGuards } from '@nestjs/common';
import { InternalGuard, PlayerGuard, PlayerRequest, RateGuard } from '../security';
import { P2pService } from './p2p.service';

@Controller('v1/p2p')
@UseGuards(RateGuard, PlayerGuard)
export class P2pController {
  constructor(@Inject(P2pService) private readonly service: P2pService) {}
  @Post('tickets') @HttpCode(200)
  tickets(@Req() request: PlayerRequest, @Body() input: unknown) { return this.service.issueTicket(request.player.id, input); }
  @Get('matches/:matchId')
  state(@Req() request: PlayerRequest, @Param('matchId') matchId: string) { return this.service.state(request.player.id, matchId); }
  @Post('settle') @HttpCode(200)
  settle(@Req() request: PlayerRequest, @Body() input: unknown) { return this.service.submit(request.player.id, input); }
}

@Controller('internal/v1/p2p')
@UseGuards(RateGuard, InternalGuard)
export class P2pInternalController {
  constructor(@Inject(P2pService) private readonly service: P2pService) {}
  @Post('matches/register') @HttpCode(200)
  register(@Body() input: unknown) { return this.service.register(input); }
  @Get('verifications')
  pending() { return this.service.pendingVerifications(); }
  @Post('verifications/claim') @HttpCode(200)
  claim(@Body() input: unknown) { return this.service.claimVerification(input); }
  @Post('verifications/renew') @HttpCode(200)
  renew(@Body() input: unknown) { return this.service.renewVerification(input); }
  @Post('verifications/relinquish') @HttpCode(200)
  relinquish(@Body() input: unknown) { return this.service.relinquishVerification(input); }
  @Get('verifications/stats')
  stats() { return this.service.verificationLeaseStats(); }
  @Post('verified') @HttpCode(200)
  verified(@Body() input: unknown) { return this.service.verified(input); }
  @Post('reject') @HttpCode(200)
  reject(@Body() input: unknown) { return this.service.reject(input); }
  @Post('sweep') @HttpCode(200)
  sweep() { return this.service.sweepExpired(); }
}
