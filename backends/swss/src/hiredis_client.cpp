// SPDX-License-Identifier: Apache-2.0
#include "switchbe/swss_backend.hpp"

#include "switchcore/registry.hpp"

#ifdef HAVE_HIREDIS
#include <hiredis/hiredis.h>
#endif

namespace switchbe::swss
{

using namespace switchcore;

#ifdef HAVE_HIREDIS

namespace
{

class HiredisClient final : public RedisClient
{
  public:
    HiredisClient(const std::string& host, int port, int db) :
        ctx(redisConnect(host.c_str(), port))
    {
        if (ctx && !ctx->err)
        {
            freeReplyObject(redisCommand(ctx, "SELECT %d", db));
        }
    }
    ~HiredisClient() override
    {
        if (ctx)
        {
            redisFree(ctx);
        }
    }

    Status apply(const std::vector<DbOp>& ops) override
    {
        if (!ctx || ctx->err)
        {
            return fail(std::string(msg::BackendApplyFailed),
                        "redis not connected");
        }
        // MULTI/EXEC: orchagent sees the whole change or none of it.
        freeReplyObject(redisCommand(ctx, "MULTI"));
        for (const auto& op : ops)
        {
            if (op.kind == DbOp::Kind::Del)
            {
                freeReplyObject(redisCommand(ctx, "DEL %s", op.key.c_str()));
                continue;
            }
            if (op.fields.empty())
            {
                // SONiC uses "NULL":"NULL" for field-less member entries.
                freeReplyObject(redisCommand(ctx, "HSET %s NULL NULL",
                                             op.key.c_str()));
                continue;
            }
            for (const auto& [f, v] : op.fields)
            {
                freeReplyObject(redisCommand(ctx, "HSET %s %s %s",
                                             op.key.c_str(), f.c_str(),
                                             v.c_str()));
            }
        }
        auto* reply =
            static_cast<redisReply*>(redisCommand(ctx, "EXEC"));
        const bool good = reply && reply->type == REDIS_REPLY_ARRAY;
        freeReplyObject(reply);
        if (!good)
        {
            return fail(std::string(msg::BackendApplyFailed),
                        "redis EXEC failed");
        }
        return ok();
    }

  private:
    redisContext* ctx;
};

} // namespace

std::unique_ptr<RedisClient> makeHiredisClient(const std::string& host,
                                               int port, int db)
{
    return std::make_unique<HiredisClient>(host, port, db);
}

#else

std::unique_ptr<RedisClient> makeHiredisClient(const std::string&, int, int)
{
    return nullptr; // built without hiredis
}

#endif

} // namespace switchbe::swss
