import { Module } from '@nestjs/common';
import { AdminGuard } from '../admin/security';
import { InternalGuard, RateGuard } from '../security';
import { PresenceAdminController, PresenceInternalController } from './presence.controller';
import { PresenceService } from './presence.service';

// Independent of PostgreSQL: both routes share this one process-local status collector.
@Module({
  controllers: [PresenceInternalController, PresenceAdminController],
  providers: [PresenceService, InternalGuard, AdminGuard, RateGuard],
  exports: [PresenceService],
})
export class PresenceModule {}
