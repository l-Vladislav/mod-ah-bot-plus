/*
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include "AuctionHouseBot.h"
#include "AuctionHouseMgr.h"
#include "Config.h"
#include "DatabaseEnv.h"
#include "Item.h"
#include "Log.h"
#include "ObjectMgr.h"
#include "Player.h"
#include <algorithm>

void AuctionHouseBot::LoadListingGroups()
{
    ListingGroups.clear();
    ListingGroupByItemID.clear();
    ListingCosts.clear();
    ListingCostVendorPrices.clear();

    ListingGroupsEnabled = sConfigMgr->GetOption<bool>("AuctionHouseBot.ListingGroups.Enabled", false);
    ListingGroupsItemsPerCycle = sConfigMgr->GetOption<uint32>("AuctionHouseBot.ListingGroups.ItemsPerCycle", 5);
    if (!ListingGroupsEnabled)
        return;

    if (QueryResult result = WorldDatabase.Query("SELECT cost_id, material, count FROM mod_auctionhousebot_listing_cost"))
    {
        do
        {
            Field* fields = result->Fetch();
            uint32 material = fields[1].Get<uint32>();
            if (sObjectMgr->GetItemTemplate(material))
                ListingCosts[fields[0].Get<uint32>()].emplace_back(material, fields[2].Get<float>());
            else
                LOG_ERROR("module", "AuctionHouseBot: Listing cost {} uses missing item {}", fields[0].Get<uint32>(), material);
        } while (result->NextRow());
    }

    if (QueryResult result = WorldDatabase.Query("SELECT DISTINCT v.item FROM npc_vendor v JOIN mod_auctionhousebot_listing_cost c ON c.material = v.item WHERE v.maxcount = 0 AND v.ExtendedCost = 0"))
    {
        do
        {
            uint32 material = result->Fetch()[0].Get<uint32>();
            ItemTemplate const* proto = sObjectMgr->GetItemTemplate(material);
            if (proto && proto->BuyPrice > 0)
                ListingCostVendorPrices[material] = float(proto->BuyPrice) / std::max<uint32>(proto->BuyCount, 1);
        } while (result->NextRow());
    }

    if (QueryResult result = WorldDatabase.Query("SELECT id, max_auctions, price_multiplier_min, price_multiplier_max FROM mod_auctionhousebot_listing_group"))
    {
        do
        {
            Field* fields = result->Fetch();
            ListingGroup& group = ListingGroups[fields[0].Get<uint8>()];
            group.MaxAuctions = fields[1].Get<uint32>();
            group.PriceMultiplierMin = std::max(fields[2].Get<float>(), 1.0f);
            group.PriceMultiplierMax = std::max(fields[3].Get<float>(), group.PriceMultiplierMin);
        } while (result->NextRow());
    }

    if (QueryResult result = WorldDatabase.Query("SELECT item, group_id, cost_id FROM mod_auctionhousebot_listing_item"))
    {
        do
        {
            Field* fields = result->Fetch();
            uint32 itemID = fields[0].Get<uint32>();
            uint8 groupID = fields[1].Get<uint8>();
            uint32 costID = fields[2].Get<uint32>();

            auto group = ListingGroups.find(groupID);
            ItemTemplate const* proto = sObjectMgr->GetItemTemplate(itemID);
            if (group == ListingGroups.end() || !proto || ListingCosts.find(costID) == ListingCosts.end())
            {
                LOG_ERROR("module", "AuctionHouseBot: Listing item {} has a missing template, group {} or cost {}", itemID, groupID, costID);
                continue;
            }
            if (proto->Bonding == BIND_WHEN_PICKED_UP || proto->Bonding == BIND_QUEST_ITEM)
                continue;

            group->second.Items.emplace_back(itemID, costID);
            ListingGroupByItemID[itemID] = groupID;
        } while (result->NextRow());
    }

    for (auto const& [groupID, group] : ListingGroups)
        LOG_INFO("module", "AuctionHouseBot: Listing group {} has {} items, {} auctions per house", groupID, group.Items.size(), group.MaxAuctions);
}

uint64 AuctionHouseBot::CalculateListingCost(uint32 costID)
{
    double cost = 0;
    for (auto const& [material, count] : ListingCosts[costID])
    {
        uint64 bid = 0;
        uint64 buyout = 0;
        CalculateItemValue(sObjectMgr->GetItemTemplate(material), bid, buyout);

        double price = double(buyout);
        auto vendorPrice = ListingCostVendorPrices.find(material);
        if (vendorPrice != ListingCostVendorPrices.end())
            price = std::min(price, double(vendorPrice->second));

        cost += price * count;
    }
    return uint64(cost);
}

void AuctionHouseBot::AddListingGroupAuctions(std::vector<Player*> const& AHBPlayers, FactionSpecificAuctionHouseConfig* config)
{
    if (!SellingBotEnabled || !ListingGroupsEnabled || ListingGroups.empty() || AHBPlayers.empty() || config->GetMaxItems() == 0)
        return;

    AuctionHouseEntry const* ahEntry = sAuctionMgr->GetAuctionHouseEntryFromFactionTemplate(config->GetAHFID());
    AuctionHouseObject* auctionHouse = sAuctionMgr->GetAuctionsMap(config->GetAHFID());
    if (!ahEntry || !auctionHouse)
        return;

    std::unordered_set<ObjectGuid::LowType> botGUIDs;
    for (Player* player : AHBPlayers)
        botGUIDs.insert(player->GetGUID().GetCounter());

    std::map<uint8, uint32> auctionCounts;
    for (auto const& [auctionID, auction] : auctionHouse->GetAuctions())
    {
        auto groupID = ListingGroupByItemID.find(auction->item_template);
        if (groupID != ListingGroupByItemID.end() && botGUIDs.count(auction->owner.GetCounter()))
            ++auctionCounts[groupID->second];
    }

    auto trans = CharacterDatabase.BeginTransaction();
    for (auto const& [groupID, group] : ListingGroups)
    {
        uint32 count = auctionCounts[groupID];
        if (group.Items.empty() || count >= group.MaxAuctions)
            continue;

        uint32 newAuctions = std::min(group.MaxAuctions - count, ListingGroupsItemsPerCycle);
        for (uint32 i = 0; i < newAuctions; ++i)
        {
            auto const& [itemID, costID] = group.Items[urand(0, group.Items.size() - 1)];
            ItemTemplate const* proto = sObjectMgr->GetItemTemplate(itemID);
            uint64 cost = CalculateListingCost(costID);
            if (!proto || cost == 0)
                continue;

            uint64 buyout = uint64(cost * frand(group.PriceMultiplierMin, group.PriceMultiplierMax));
            buyout = std::max<uint64>(buyout, uint64(proto->SellPrice * (1.0f + BuyoutBelowVendorVariationAddPercent)));
            buyout = std::min<uint64>(buyout, MaxBuyoutPriceInCopper);
            uint64 bid = std::max<uint64>(1, uint64(buyout * frand(0.9f, 1.0f)));

            Player* owner = AHBPlayers[urand(0, AHBPlayers.size() - 1)];
            Item* item = Item::CreateItem(itemID, 1, owner);
            if (!item)
                continue;
            item->AddToUpdateQueueOf(owner);

            uint32 expireTime = urand(ListingExpireTimeInSecondsMin, ListingExpireTimeInSecondsMax);

            AuctionEntry* auction = new AuctionEntry();
            auction->Id = sObjectMgr->GenerateAuctionID();
            auction->houseId = AuctionHouseId(config->GetAHID());
            auction->item_guid = item->GetGUID();
            auction->item_template = item->GetEntry();
            auction->itemCount = item->GetCount();
            auction->owner = owner->GetGUID();
            auction->startbid = bid;
            auction->buyout = buyout;
            auction->bid = 0;
            auction->deposit = sAuctionMgr->GetAuctionDeposit(ahEntry, expireTime, item, 1);
            auction->expire_time = time_t(expireTime) + time(nullptr);
            auction->auctionHouseEntry = ahEntry;
            item->SaveToDB(trans);
            item->RemoveFromUpdateQueueOf(owner);
            sAuctionMgr->AddAItem(item);
            auctionHouse->AddAuction(auction);
            auction->SaveToDB(trans);
        }
    }
    CharacterDatabase.CommitTransaction(trans);
}
