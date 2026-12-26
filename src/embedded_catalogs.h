/* Loads and finalizes all compiled-in game catalogs once per process.
 *
 * Kept in a separate leaf target from //src:catalogs so //src:embedded_data is
 * never pulled into //src:game_state, //server:ms_server, or runfile data
 * tests.
 */
#ifndef MS_SRC_EMBEDDED_CATALOGS_H_
#define MS_SRC_EMBEDDED_CATALOGS_H_

#include "src/catalogs.h"

namespace ms {

const Catalogs& EmbeddedCatalogs();

}  // namespace ms

#endif  // MS_SRC_EMBEDDED_CATALOGS_H_
