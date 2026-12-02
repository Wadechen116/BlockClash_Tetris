import { Module } from '@nestjs/common';
import { EconomyModule } from './economy.module';
import { AdminModule } from './admin/admin.module';
import { PresenceModule } from './presence/presence.module';
import { OnlineModule } from './online/online.module';

@Module({ imports: [EconomyModule, AdminModule, PresenceModule, OnlineModule] })
export class AppModule {}
