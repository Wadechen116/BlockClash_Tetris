import { Module } from '@nestjs/common';
import { EconomyModule } from './economy.module';
import { AdminModule } from './admin/admin.module';
import { PresenceModule } from './presence/presence.module';

@Module({ imports: [EconomyModule, AdminModule, PresenceModule] })
export class AppModule {}
