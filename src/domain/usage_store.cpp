#include "domain/usage_store.h"

#include "domain/contract.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

void forEachMessage(const UsageReader &reader, const std::string &provider, std::int64_t since,
                    MessageVisitor &visitor) {
    // A response is stored under a provider, and read back by its name.
    ALLOT_EXPECT(!provider.empty());
    MessageCursor cursor;
    cursor.ts = since;
    std::vector<Message> page;
    page.reserve(MessagePageSize);
    // loop bound: each page that has responses moves the cursor past them, and
    // the store holds finitely many; an empty page ends the loop.
    while (true) {
        const std::size_t before = cursor.delivered;
        reader.nextMessages(provider, cursor, page);
        if (page.empty())
            return;
        // A page is at most the size asked for, and the cursor moved past all of it.
        ALLOT_EXPECT(page.size() <= MessagePageSize);
        ALLOT_EXPECT(cursor.delivered == before + page.size());
        for (const Message &m : page)
            visitor.visit(m);
    }
}
