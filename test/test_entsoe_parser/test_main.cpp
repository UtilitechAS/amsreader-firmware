/**
 * @copyright Utilitech AS 2023-2026
 * License: Fair Source
 */

#include <unity.h>
#include <cstring>

#include "EntsoeA44Parser.h"

void setUp(void) {}
void tearDown(void) {}

static void parsePrice(PricesContainer& prices, const char* unit, const char* resolution) {
    char xml[256];
    snprintf(xml, sizeof(xml),
        "<currency_Unit.name>EUR</currency_Unit.name>"
        "<price_Measure_Unit.name>%s</price_Measure_Unit.name>"
        "<Period><resolution>%s</resolution><Point><position>1</position>"
        "<price.amount>139.89</price.amount></Point></Period>",
        unit, resolution);
    EntsoeA44Parser parser(&prices);
    parser.write(reinterpret_cast<const uint8_t*>(xml), strlen(xml));
}

void test_megawatt_hour_price_is_converted_to_kilowatt_hour(void) {
    char source[] = "EOE";
    PricesContainer prices(source);
    parsePrice(prices, "MWH", "PT15M");

    TEST_ASSERT_EQUAL_STRING("EUR", prices.getCurrency());
    TEST_ASSERT_EQUAL_UINT8(15, prices.getResolutionInMinutes());
    TEST_ASSERT_EQUAL_UINT8(100, prices.getNumberOfPoints());
    TEST_ASSERT_FLOAT_WITHIN(0.00001f, 0.13989f, prices.getPrice(0, PRICE_DIRECTION_IMPORT));
}

void test_kilowatt_hour_price_is_not_scaled(void) {
    char source[] = "EOE";
    PricesContainer prices(source);
    parsePrice(prices, "KWH", "PT60M");

    TEST_ASSERT_EQUAL_UINT8(60, prices.getResolutionInMinutes());
    TEST_ASSERT_EQUAL_UINT8(25, prices.getNumberOfPoints());
    TEST_ASSERT_FLOAT_WITHIN(0.00001f, 139.89f, prices.getPrice(0, PRICE_DIRECTION_IMPORT));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_megawatt_hour_price_is_converted_to_kilowatt_hour);
    RUN_TEST(test_kilowatt_hour_price_is_not_scaled);
    return UNITY_END();
}
