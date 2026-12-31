// other_user.test.ts runs this program as another user.
import { Client, hello } from "./broker_client";

const client = await Client.connect(process.argv[2]);
console.log("connected");
client.send(hello());
console.log((await client.next()) === undefined ? "closed with no packet" : "accepted");
process.exit(0);
