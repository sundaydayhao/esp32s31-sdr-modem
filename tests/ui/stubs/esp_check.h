#pragma once
#define ESP_RETURN_ON_FALSE(a, err, tag, msg) do { if (!(a)) return (err); } while (0)
